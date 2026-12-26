#ifndef LIBRARY_CONFIG_ENV_LOOKUP_H
#define LIBRARY_CONFIG_ENV_LOOKUP_H

#include <stdbool.h>
#include <stddef.h>

#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"

#include "configPlatformEnv.h"

typedef FunPlatformEnvStatus (*FunConfigEnvLookupFn)(const char *name,
													 char *out_buf,
													 size_t buf_size,
													 size_t *out_len,
													 void *context);

typedef struct {
	FunConfigEnvLookupFn lookup;
	void *context;
} FunConfigEnvLookup;

/* Allocator callback used by the environment name builder and lookup seam. */
typedef MemoryResult (*FunConfigAllocFn)(size_t size, void *context);

/*
 * Sized environment lookup helper.
 *
 * Calls lookup.lookup with a 1024-byte stack buffer first; on
 * FUN_PLATFORM_ENV_TOO_SMALL it grows to an exact-size heap buffer and retries
 * for at most 4 attempts. A TOO_SMALL response on the final attempt is not
 * resized: it frees any heap buffer and returns
 * ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED. On success either *out_found == false
 * with *out_value == NULL (NOT_FOUND) or *out_found == true with *out_value an
 * owned exact-size copy (free with fun_memory_free()). On error *out_value is
 * NULL and *out_found is false. Invalid arguments return NULL_POINTER.
 */
ErrorResult fun_config_env_lookup_value(FunConfigEnvLookup lookup,
										const char *env_name, char **out_value,
										bool *out_found);

/*
 * Allocator-injection variant used by production via fun_config_env_lookup_value
 * and by deterministic tests to exercise allocation failures of the temporary
 * retry buffer and the owned FOUND copy.
 */
ErrorResult fun_config_env_lookup_value_with_alloc(
	FunConfigEnvLookup lookup, const char *env_name, char **out_value,
	bool *out_found, FunConfigAllocFn alloc, void *context);

/*
 * Build the full-length "{SANITISED_APP}_{KEY}" environment variable name
 * with the app prefix uppercased and non-[A-Za-z0-9] mapped to '_' and the key
 * uppercased with '.' mapped to '_'. There is no length cap. On success
 * *out_name is an owned copy (free with fun_memory_free()); on error
 * *out_name is NULL.
 */
ErrorResult fun_config_build_env_name(const char *app_name, const char *key,
									  FunConfigAllocFn alloc, void *context,
									  char **out_name);

#endif /* LIBRARY_CONFIG_ENV_LOOKUP_H */
