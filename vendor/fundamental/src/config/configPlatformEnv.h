#ifndef LIBRARY_CONFIG_PLATFORM_ENV_H
#define LIBRARY_CONFIG_PLATFORM_ENV_H

#include <stddef.h>

/*
 * Platform environment lookup contract.
 *
 * Arguments: name non-NULL and non-empty, out_buf non-NULL, buf_size > 0,
 * out_len non-NULL. Any violation returns FUN_PLATFORM_ENV_ERROR (setting
 * *out_len = 0 when out_len is non-NULL) before touching the environment.
 *
 * - FUN_PLATFORM_ENV_FOUND: out_buf holds the NUL-terminated value; *out_len is
 *   the value length EXCLUDING the terminating NUL and is strictly < buf_size.
 * - FUN_PLATFORM_ENV_NOT_FOUND: *out_len = 0; out_buf untouched.
 * - FUN_PLATFORM_ENV_TOO_SMALL: *out_len is the required buffer size INCLUDING
 *   the terminating NUL (value length + 1, at least 1); never returned with
 *   *out_len <= buf_size. No more than buf_size bytes are written to out_buf
 *   (the prefix contents are unspecified).
 * - FUN_PLATFORM_ENV_ERROR: invalid arguments or a platform open/read/query
 *   failure; *out_len = 0; distinct from NOT_FOUND.
 */
typedef enum {
	FUN_PLATFORM_ENV_FOUND = 0,
	FUN_PLATFORM_ENV_NOT_FOUND = 1,
	FUN_PLATFORM_ENV_TOO_SMALL = 2,
	FUN_PLATFORM_ENV_ERROR = 3
} FunPlatformEnvStatus;

FunPlatformEnvStatus fun_platform_env_lookup(const char *name, char *out_buf,
											 size_t buf_size, size_t *out_len);

#endif /* LIBRARY_CONFIG_PLATFORM_ENV_H */
