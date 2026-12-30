/*
 * Windows AMD64 platform implementation for config module.
 *
 * Provides:
 *   fun_arch_set_envp           - Set mock environment pointer for tests
 *   fun_platform_env_lookup     - Read env var using GetEnvironmentVariableA()
 *   fun_platform_get_executable_dir - Get directory of running executable
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

#include "../../../src/config/configPlatformEnv.h"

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
 * GetEnvironmentVariableA(). Empty, absent, long and too-small values follow
 * the unified platform contract in configPlatformEnv.h (no truncation).
 */
FunPlatformEnvStatus fun_platform_env_lookup(const char *name, char *out_buf,
											 size_t buf_size, size_t *out_len)
{
	if (out_len)
		*out_len = 0;
	if (!name || name[0] == '\0' || !out_buf || buf_size == 0 || !out_len)
		return FUN_PLATFORM_ENV_ERROR;

	/* Check mock environment first (for tests) */
	const char **envp = fun_arch_get_envp();
	if (envp) {
		size_t name_len = 0;
		while (name[name_len])
			name_len++;

		for (int i = 0; envp[i] != NULL; i++) {
			const char *e = envp[i];
			size_t j;
			for (j = 0; j < name_len; j++) {
				if (e[j] != name[j])
					break;
			}
			if (j == name_len && e[j] == '=') {
				const char *val = e + j + 1;
				size_t len = 0;
				while (val[len])
					len++;
				if (len + 1 > buf_size) {
					*out_len = len + 1;
					return FUN_PLATFORM_ENV_TOO_SMALL;
				}
				for (size_t k = 0; k < len; k++)
					out_buf[k] = val[k];
				out_buf[len] = '\0';
				*out_len = len;
				return FUN_PLATFORM_ENV_FOUND;
			}
		}
		return FUN_PLATFORM_ENV_NOT_FOUND;
	}

	/* No mock environment - use real Windows environment. */
	SetLastError(ERROR_SUCCESS);
	DWORD needed = GetEnvironmentVariableA(name, NULL, 0);
	if (needed == 0) {
		DWORD last_error = GetLastError();
		if (last_error == ERROR_ENVVAR_NOT_FOUND)
			return FUN_PLATFORM_ENV_NOT_FOUND;
		if (last_error == ERROR_SUCCESS) {
			/* Present with an empty value (legacy empty-query case). */
			out_buf[0] = '\0';
			*out_len = 0;
			return FUN_PLATFORM_ENV_FOUND;
		}
		return FUN_PLATFORM_ENV_ERROR;
	}
	if (needed == 1) {
		/* Present with an empty value: required size includes NUL. */
		out_buf[0] = '\0';
		*out_len = 0;
		return FUN_PLATFORM_ENV_FOUND;
	}
	if ((size_t)needed > buf_size) {
		*out_len = (size_t)needed;
		return FUN_PLATFORM_ENV_TOO_SMALL;
	}

	DWORD capacity = buf_size > (size_t)0xFFFFFFFFu ? (DWORD)0xFFFFFFFFu :
													  (DWORD)buf_size;
	SetLastError(ERROR_SUCCESS);
	DWORD got = GetEnvironmentVariableA(name, out_buf, capacity);
	if (got == 0) {
		DWORD last_error = GetLastError();
		if (last_error == ERROR_ENVVAR_NOT_FOUND)
			return FUN_PLATFORM_ENV_NOT_FOUND;
		if (last_error == ERROR_SUCCESS) {
			out_buf[0] = '\0';
			*out_len = 0;
			return FUN_PLATFORM_ENV_FOUND;
		}
		return FUN_PLATFORM_ENV_ERROR;
	}
	if (got >= capacity) {
		/* The value grew between the size query and the copy. */
		if ((size_t)got > buf_size) {
			*out_len = (size_t)got;
			return FUN_PLATFORM_ENV_TOO_SMALL;
		}
		return FUN_PLATFORM_ENV_ERROR;
	}
	out_buf[got] = '\0';
	*out_len = (size_t)got;
	return FUN_PLATFORM_ENV_FOUND;
}

/*
 * Get the directory containing the running executable.
 *
 * Reads the path with GetModuleFileNameW(), strips the filename in UTF-16
 * and converts the directory to UTF-8 with WideCharToMultiByte(CP_UTF8).
 *
 * @param out_dir   Buffer to receive the directory path (null-terminated)
 * @param buf_size  Size of out_dir in bytes
 * @return 0 on success, -1 on error
 */
int fun_platform_get_executable_dir(char *out_dir, size_t buf_size)
{
	if (!out_dir || buf_size < 2 || buf_size > (size_t)0x7FFFFFFF)
		return -1;

	wchar_t wide[32768];
	DWORD capacity = (DWORD)(sizeof(wide) / sizeof(wide[0]));
	DWORD len = GetModuleFileNameW(NULL, wide, capacity);
	if (len == 0 || len >= capacity)
		return -1;

	/* Strip the filename, keep the directory */
	int last_sep = -1;
	for (DWORD i = 0; i < len; i++) {
		if (wide[i] == L'\\' || wide[i] == L'/')
			last_sep = (int)i;
	}

	if (last_sep < 0) {
		wide[0] = L'.';
		wide[1] = L'\0';
	} else {
		wide[last_sep] = L'\0';
	}

	int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
	if (needed <= 0)
		return -1;
	if ((size_t)needed > buf_size)
		return -1;

	int written = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out_dir,
									  (int)buf_size, NULL, NULL);
	if (written <= 0)
		return -1;

	return 0;
}
