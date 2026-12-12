/*
 * Windows AMD64 platform implementation for config module.
 *
 * Provides:
 *   fun_arch_set_envp           - Set mock environment pointer for tests
 *   fun_platform_env_lookup     - Read env var using GetEnvironmentVariableA()
 *   fun_platform_get_executable_dir - Get directory of running executable
 *   fun_platform_read_text_file - Read a text file of unknown size
 *   fun_platform_get_file_size  - Size of an existing file
 *   fun_platform_write_text_file - Replace an existing file's contents
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Saved environment from startup - NULL by default for tests */
static const char **fun_arch_envp_local = NULL;

/* Getter/setter for environment pointer - used by tests to inject mock env */
const char **fun_arch_get_envp(void)
{
	return fun_arch_envp_local;
}

void fun_arch_set_envp(const char **envp)
{
	fun_arch_envp_local = envp;
}

/*
 * Look up an environment variable by its fully-transformed name.
 *
 * Checks fun_arch_envp_local first (for tests), then falls back to
 * GetEnvironmentVariableA().
 *
 * @param env_var_name  Null-terminated env var name (e.g., "MYAPP_DATABASE_HOST")
 * @param out_buf       Buffer to receive the value
 * @param buf_size      Size of out_buf in bytes
 * @return 0 on success, -1 if not found or buf_size too small
 */
int fun_platform_env_lookup(const char *env_var_name, char *out_buf,
							size_t buf_size)
{
	if (!env_var_name || !out_buf || buf_size == 0)
		return -1;

	/* Check mock environment first (for tests) */
	const char **envp = fun_arch_get_envp();
	if (envp) {
		size_t name_len = 0;
		while (env_var_name[name_len])
			name_len++;

		for (int i = 0; envp[i] != NULL; i++) {
			const char *e = envp[i];
			size_t j;
			for (j = 0; j < name_len; j++) {
				if (e[j] != env_var_name[j])
					break;
			}
			if (j == name_len && e[j] == '=') {
				const char *val = e + j + 1;
				size_t k = 0;
				while (val[k] && k < buf_size - 1) {
					out_buf[k] = val[k];
					k++;
				}
				out_buf[k] = '\0';
				return 0;
			}
		}
		return -1;
	}

	/* No mock environment - use real Windows environment */
	SetLastError(ERROR_SUCCESS);
	DWORD result =
		GetEnvironmentVariableA(env_var_name, out_buf, (DWORD)buf_size);
	if (result == 0) {
		/* 0 is "not found" or "present with an empty value"; only the
		 * former carries ERROR_ENVVAR_NOT_FOUND. An empty value must win
		 * over lower-priority sources like it does on Linux. */
		if (GetLastError() == ERROR_ENVVAR_NOT_FOUND)
			return -1;
		out_buf[0] = '\0';
		return 0;
	}
	if (result >= (DWORD)buf_size)
		return -1;

	return 0;
}

/*
 * Get the directory containing the running executable.
 *
 * Uses GetModuleFileNameA() to find the executable path.
 *
 * @param out_dir   Buffer to receive the directory path (null-terminated)
 * @param buf_size  Size of out_dir in bytes
 * @return 0 on success, -1 on error
 */
int fun_platform_get_executable_dir(char *out_dir, size_t buf_size)
{
	if (!out_dir || buf_size < 2)
		return -1;

	DWORD len = GetModuleFileNameA(NULL, out_dir, (DWORD)(buf_size - 1));
	if (len == 0 || len >= (DWORD)(buf_size - 1))
		return -1;

	out_dir[len] = '\0';

	/* Strip the filename, keep the directory */
	int last_sep = -1;
	for (int i = 0; i < (int)len; i++) {
		if (out_dir[i] == '\\' || out_dir[i] == '/')
			last_sep = i;
	}

	if (last_sep < 0) {
		out_dir[0] = '.';
		out_dir[1] = '\0';
	} else {
		out_dir[last_sep] = '\0';
	}

	return 0;
}

/* Forward declaration: the read helper below refuses reparse points too. */
static bool fun_platform_is_reparse_point(HANDLE handle);

/*
 * Read an entire text file into a buffer.
 *
 * Only regular files are read: symbolic links and other reparse points are
 * opened as the link itself (FILE_FLAG_OPEN_REPARSE_POINT) and refused, so an
 * INI path cannot disclose another file.
 *
 * @param path           Path to the file
 * @param buffer         Output buffer
 * @param max_size       Maximum bytes to read (buffer must be at least max_size+1)
 * @param out_bytes_read Set to actual bytes read on success
 * @return 0 on success, -1 if file not found, -2 on other error
 */
int fun_platform_read_text_file(const char *path, char *buffer, size_t max_size,
								size_t *out_bytes_read)
{
	if (!path || !buffer || !out_bytes_read || max_size == 0)
		return -2;

	HANDLE hFile =
		CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (hFile == INVALID_HANDLE_VALUE) {
		DWORD err = GetLastError();
		return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ?
				   -1 :
				   -2;
	}

	if (fun_platform_is_reparse_point(hFile)) {
		CloseHandle(hFile);
		return -1;
	}

	DWORD bytes_read = 0;
	BOOL ok = ReadFile(hFile, buffer, (DWORD)max_size, &bytes_read, NULL);
	CloseHandle(hFile);

	if (!ok)
		return -2;

	buffer[bytes_read] = '\0';
	*out_bytes_read = (size_t)bytes_read;
	return 0;
}

/*
 * Symlinks/junctions must never become INI write targets: a file swapped for a
 * link between load and write would otherwise redirect the write.
 */
static bool fun_platform_is_reparse_point(HANDLE handle)
{
	BY_HANDLE_FILE_INFORMATION info;
	if (!GetFileInformationByHandle(handle, &info))
		return true; /* unknown: treat as unsafe */
	return (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

/*
 * Get the size in bytes of an existing file.
 *
 * @param path      Path to the file
 * @param out_size  Receives the size on success
 * @return 0 on success, -1 if the file does not exist, -2 on other error
 */
int fun_platform_get_file_size(const char *path, size_t *out_size)
{
	if (!path || !out_size)
		return -2;

	HANDLE hFile =
		CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (hFile == INVALID_HANDLE_VALUE) {
		DWORD err = GetLastError();
		return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ?
				   -1 :
				   -2;
	}

	if (fun_platform_is_reparse_point(hFile)) {
		CloseHandle(hFile);
		return -1;
	}

	LARGE_INTEGER size;
	BOOL ok = GetFileSizeEx(hFile, &size);
	CloseHandle(hFile);

	if (!ok || size.QuadPart < 0)
		return -2;

	*out_size = (size_t)size.QuadPart;
	return 0;
}

/*
 * Replace an existing file's contents with len bytes.
 *
 * The file is opened with OPEN_EXISTING, so a missing file is never created.
 * The handle is truncated to the written length afterwards, so shorter content
 * leaves no stale tail.
 *
 * @param path  Path to the file
 * @param data  Bytes to write
 * @param len   Number of bytes
 * @return 0 on success, -1 if the file does not exist, -2 on other error
 */
int fun_platform_write_text_file(const char *path, const char *data, size_t len)
{
	if (!path || !data)
		return -2;

	HANDLE hFile =
		CreateFileA(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (hFile == INVALID_HANDLE_VALUE) {
		DWORD err = GetLastError();
		return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ?
				   -1 :
				   -2;
	}

	if (fun_platform_is_reparse_point(hFile)) {
		CloseHandle(hFile);
		return -1;
	}

	BOOL ok = TRUE;
	size_t total = 0;
	while (total < len) {
		size_t remaining = len - total;
		DWORD chunk = (DWORD)(remaining > 0x7FFFFFFF ? 0x7FFFFFFF : remaining);
		DWORD written = 0;
		if (!WriteFile(hFile, data + total, chunk, &written, NULL) ||
			written == 0) {
			ok = FALSE;
			break;
		}
		total += (size_t)written;
	}

	if (ok && !SetEndOfFile(hFile))
		ok = FALSE;

	CloseHandle(hFile);
	return ok ? 0 : -2;
}
