#ifndef LIBRARY_CONFIG_ENV_STREAM_H
#define LIBRARY_CONFIG_ENV_STREAM_H

#include <stddef.h>

#include "configPlatformEnv.h"

/*
 * Environment stream reader callback.
 * Returns > 0 bytes read, 0 on EOF, or < 0 on failure.
 */
typedef long (*FunConfigEnvReadFn)(void *context, char *buffer, size_t size);

/*
 * Parse a NUL-separated environment stream for `name` and return its value
 * under the fun_platform_env_lookup contract. Validates the platform lookup
 * arguments plus read_fn != NULL (invalid -> FUN_PLATFORM_ENV_ERROR, with
 * *out_len = 0 when non-NULL). A reader failure maps to FUN_PLATFORM_ENV_ERROR.
 */
FunPlatformEnvStatus
fun_config_env_stream_lookup(const char *name, FunConfigEnvReadFn read_fn,
							 void *reader_context, char *out_buf,
							 size_t buf_size, size_t *out_len);

#endif /* LIBRARY_CONFIG_ENV_STREAM_H */
