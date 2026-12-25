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
