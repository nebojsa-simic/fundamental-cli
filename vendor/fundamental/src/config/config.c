/*
 * Config module core implementation.
 *
 * Manages configuration from three cascading sources:
 *   CLI args  (--config:key=value)  - highest priority
 *   Env vars  (APPNAME_KEY)         - middle priority
 *   INI file  ({exe_dir}/{app}.ini) - lowest priority
 */

#include "fundamental/config/config.h"
#include "fundamental/async/async.h"
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/hashmap/hashmap.h"
#include "fundamental/memory/memory.h"
#include "fundamental/stream/stream.h"
#include "fundamental/string/string.h"
#include "fundamental/filesystem/filesystem.h"

#include "cliParser.h"
#include "configEnvLookup.h"
#include "configInternal.h"
#include "configIniPlatform.h"
#include "configPlatformEnv.h"
#include "iniParser.h"
#include "iniWriter.h"

/* Global config instance for startup Phase 4 */
Config g_config;
static bool g_config_initialized = false;

/* Register config shutdown handler */

/*
 * Get the global config instance.
 * Returns a pointer to the global config struct, or NULL before init.
 */
Config *fun_config_get_global(void)
{
	return g_config_initialized ? &g_config : NULL;
}

/* ------------------------------------------------------------------
 * Platform functions (implemented in arch/config/{platform}/env.c)
 * ------------------------------------------------------------------ */

/* Get the directory of the running executable.
 * Returns 0 on success, -1 on error. */
int fun_platform_get_executable_dir(char *out_dir, size_t buf_size);

/* True when app_name can be joined as a single path component */
static bool cfg_app_name_is_single_component(const char *app_name);

/* ------------------------------------------------------------------
 * HashMap helpers for string keys (char**)
 * The hashmap copies sizeof(char*) bytes from &key_ptr, storing the pointer.
 * These functions dereference the stored char** to get the actual string.
 * ------------------------------------------------------------------ */

uint64_t config_map_hash_string(const void *key)
{
	const char *str = *(const char **)key;
	if (!str)
		return 0;
	uint64_t hash = 14695981039346656037ULL;
	while (*str) {
		hash ^= (uint8_t)*str++;
		hash *= 1099511628211ULL;
	}
	return hash;
}

bool config_map_equals_string(const void *k1, const void *k2)
{
	const char *s1 = *(const char **)k1;
	const char *s2 = *(const char **)k2;
	if (!s1 || !s2)
		return s1 == s2;
	while (*s1 && (*s1 == *s2)) {
		s1++;
		s2++;
	}
	return *s1 == *s2;
}

/* Create a string→string HashMap using the config hash/equals functions */
static HashMapResult config_create_map(void)
{
	return fun_hashmap_create(sizeof(char *), sizeof(char *), 16,
							  config_map_hash_string, config_map_equals_string);
}

/* ------------------------------------------------------------------
 * String helpers (no stdlib)
 * ------------------------------------------------------------------ */

static size_t cfg_strlen(const char *s)
{
	if (!s)
		return 0;
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

/* Copy src into dst (up to dst_size-1 chars, always null-terminates) */
static void cfg_strncpy(char *dst, const char *src, size_t dst_size)
{
	if (!dst || !src || dst_size == 0)
		return;
	size_t i = 0;
	while (i < dst_size - 1 && src[i]) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

/* ------------------------------------------------------------------
 * Environment lookup helper and transformed-name builder (D4)
 * ------------------------------------------------------------------ */

#define CONFIG_ENV_INITIAL_BUFFER 1024u
#define CONFIG_ENV_LOOKUP_MAX_ATTEMPTS 4u

static FunPlatformEnvStatus config_platform_env_lookup_adapter(const char *name,
															   char *out_buf,
															   size_t buf_size,
															   size_t *out_len,
															   void *context)
{
	(void)context;
	return fun_platform_env_lookup(name, out_buf, buf_size, out_len);
}

static FunConfigEnvLookup config_production_env_lookup(void)
{
	FunConfigEnvLookup lookup;
	lookup.lookup = config_platform_env_lookup_adapter;
	lookup.context = NULL;
	return lookup;
}

static MemoryResult config_memory_allocate_adapter(size_t size, void *context)
{
	(void)context;
	return fun_memory_allocate(size);
}

static void config_free_buffer(char *buffer)
{
	if (!buffer)
		return;
	Memory memory = buffer;
	(void)fun_memory_free(&memory);
}

ErrorResult fun_config_env_lookup_value_with_alloc(
	FunConfigEnvLookup lookup, const char *env_name, char **out_value,
	bool *out_found, FunConfigAllocFn alloc, void *context)
{
	if (out_value)
		*out_value = NULL;
	if (out_found)
		*out_found = false;
	if (!alloc || !out_value || !out_found)
		return ERROR_RESULT_NULL_POINTER;
	if (!lookup.lookup || !env_name)
		return ERROR_RESULT_NULL_POINTER;

	char stack_buf[CONFIG_ENV_INITIAL_BUFFER];
	char *buf = stack_buf;
	char *heap_buf = NULL;
	size_t capacity = CONFIG_ENV_INITIAL_BUFFER;

	for (unsigned attempt = 0; attempt < CONFIG_ENV_LOOKUP_MAX_ATTEMPTS;
		 attempt++) {
		size_t len = 0;
		FunPlatformEnvStatus status =
			lookup.lookup(env_name, buf, capacity, &len, lookup.context);

		if (status == FUN_PLATFORM_ENV_FOUND) {
			if (len >= capacity || buf[len] != '\0') {
				config_free_buffer(heap_buf);
				return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
			}
			MemoryResult copy_alloc = alloc(len + 1, context);
			if (fun_error_is_error(copy_alloc.error)) {
				config_free_buffer(heap_buf);
				return copy_alloc.error;
			}
			char *copy = (char *)copy_alloc.value;
			for (size_t i = 0; i < len; i++)
				copy[i] = buf[i];
			copy[len] = '\0';
			config_free_buffer(heap_buf);
			*out_value = copy;
			*out_found = true;
			return ERROR_RESULT_NO_ERROR;
		}
		if (status == FUN_PLATFORM_ENV_NOT_FOUND) {
			config_free_buffer(heap_buf);
			return ERROR_RESULT_NO_ERROR;
		}
		if (status == FUN_PLATFORM_ENV_TOO_SMALL) {
			if (len == 0 || len <= capacity || len > SIZE_MAX - 1) {
				config_free_buffer(heap_buf);
				return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
			}
			if (attempt + 1 >= CONFIG_ENV_LOOKUP_MAX_ATTEMPTS) {
				config_free_buffer(heap_buf);
				return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
			}
			MemoryResult new_alloc = alloc(len, context);
			if (fun_error_is_error(new_alloc.error)) {
				config_free_buffer(heap_buf);
				return new_alloc.error;
			}
			config_free_buffer(heap_buf);
			heap_buf = (char *)new_alloc.value;
			buf = heap_buf;
			capacity = len;
			continue;
		}
		/* FUN_PLATFORM_ENV_ERROR or an unknown status */
		config_free_buffer(heap_buf);
		return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
	}

	config_free_buffer(heap_buf);
	return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
}

ErrorResult fun_config_env_lookup_value(FunConfigEnvLookup lookup,
										const char *env_name, char **out_value,
										bool *out_found)
{
	return fun_config_env_lookup_value_with_alloc(
		lookup, env_name, out_value, out_found, config_memory_allocate_adapter,
		NULL);
}

static char config_env_app_char(char c)
{
	if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		  (c >= '0' && c <= '9')))
		return '_';
	if (c >= 'a' && c <= 'z')
		return (char)(c - 32);
	return c;
}

static char config_env_key_char(char c)
{
	if (c >= 'a' && c <= 'z')
		c = (char)(c - 32);
	if (c == '.')
		c = '_';
	return c;
}

ErrorResult fun_config_build_env_name(const char *app_name, const char *key,
									  FunConfigAllocFn alloc, void *context,
									  char **out_name)
{
	if (!out_name)
		return ERROR_RESULT_NULL_POINTER;
	*out_name = NULL;
	if (!app_name || !key || !alloc)
		return ERROR_RESULT_NULL_POINTER;

	size_t app_len = cfg_strlen(app_name);
	size_t key_len = cfg_strlen(key);
	if (key_len > SIZE_MAX - 2 || app_len > SIZE_MAX - 2 - key_len)
		return ERROR_RESULT_INTEGER_OVERFLOW;
	size_t size = app_len + key_len + 2;

	MemoryResult alloc_result = alloc(size, context);
	if (fun_error_is_error(alloc_result.error)) {
		*out_name = NULL;
		return alloc_result.error;
	}
	char *name = (char *)alloc_result.value;
	size_t i = 0;
	for (size_t j = 0; j < app_len; j++)
		name[i++] = config_env_app_char(app_name[j]);
	name[i++] = '_';
	for (size_t j = 0; j < key_len; j++)
		name[i++] = config_env_key_char(key[j]);
	name[i] = '\0';
	*out_name = name;
	return ERROR_RESULT_NO_ERROR;
}

/* ------------------------------------------------------------------
 * Boolean and integer value parsers (tasks 65-74)
 * ------------------------------------------------------------------ */

/* Case-insensitive compare of s against target (target must be lowercase) */
static bool cfg_iequal(const char *s, const char *target)
{
	while (*target) {
		char c = *s;
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
		if (c != *target)
			return false;
		s++;
		target++;
	}
	return *s == '\0';
}

/* Parse boolean string value. Returns error on invalid input. */
static ErrorResult fun_parse_bool(const char *value, bool *out_result)
{
	if (!value || !out_result)
		return ERROR_RESULT_NULL_POINTER;

	if (cfg_iequal(value, "true") || cfg_iequal(value, "1") ||
		cfg_iequal(value, "yes")) {
		*out_result = true;
		return ERROR_RESULT_NO_ERROR;
	}

	if (cfg_iequal(value, "false") || cfg_iequal(value, "0") ||
		cfg_iequal(value, "no")) {
		*out_result = false;
		return ERROR_RESULT_NO_ERROR;
	}

	return ERROR_RESULT_CONFIG_PARSE_ERROR;
}

/* Parse decimal integer string value. Returns error on invalid input. */
static ErrorResult fun_parse_int(const char *value, int64_t *out_result)
{
	if (!value || !out_result)
		return ERROR_RESULT_NULL_POINTER;

	const char *p = value;
	int64_t result = 0;
	int negative = 0;

	if (*p == '-') {
		negative = 1;
		p++;
	} else if (*p == '+') {
		p++;
	}

	/* Must have at least one digit */
	if (*p < '0' || *p > '9')
		return ERROR_RESULT_CONFIG_PARSE_ERROR;

	const char *start = p;
	while (*p >= '0' && *p <= '9') {
		int64_t digit = *p - '0';
		/* Simple overflow check (not exhaustive) */
		if (result > (9223372036854775807LL - digit) / 10)
			return ERROR_RESULT_CONFIG_PARSE_ERROR;
		result = result * 10 + digit;
		p++;
	}

	/* Trailing non-digit characters make it invalid */
	if (*p != '\0')
		return ERROR_RESULT_CONFIG_PARSE_ERROR;

	(void)start; /* suppress unused warning */
	*out_result = negative ? -result : result;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_lookup_key(Config *config, const char *key,
										 const char **out_value);

/* ------------------------------------------------------------------
 * Cascade lookup: CLI → env → INI
 * Returns the lookup error and stores an owned value pointer in *out_value.
 * For env hits, copies key and value into env_map (owned exact-size copies).
 * ------------------------------------------------------------------ */
static ErrorResult config_cascade_lookup_cli_env(Config *config,
												 const char *key,
												 const char **out_value)
{
	*out_value = NULL;

	/* 1. CLI map */
	if (config->cli_map_valid) {
		char *val = NULL;
		ErrorResult err = fun_hashmap_get(&config->cli_map, &key, &val);
		if (fun_error_is_ok(err)) {
			*out_value = val;
			return ERROR_RESULT_NO_ERROR;
		}
		if (err.code != ERROR_CODE_KEY_NOT_FOUND)
			return err;
	}

	/* 2. Environment (no identity means no environment prefix) */
	if (config->env_map_valid && config->app_name_buf[0] != '\0') {
		char *val = NULL;
		ErrorResult err = fun_hashmap_get(&config->env_map, &key, &val);
		if (fun_error_is_ok(err)) {
			*out_value = val;
			return ERROR_RESULT_NO_ERROR;
		}
		if (err.code != ERROR_CODE_KEY_NOT_FOUND)
			return err;

		char *env_name = NULL;
		err = fun_config_build_env_name(config->app_name_buf, key,
										config_memory_allocate_adapter, NULL,
										&env_name);
		if (fun_error_is_error(err))
			return err;

		char *env_value = NULL;
		bool found = false;
		err = fun_config_env_lookup_value(config_production_env_lookup(),
										  env_name, &env_value, &found);
		Memory env_name_mem = env_name;
		(void)fun_memory_free(&env_name_mem);
		if (fun_error_is_error(err))
			return err;

		if (found) {
			size_t key_len = cfg_strlen(key);
			MemoryResult key_alloc = fun_memory_allocate(key_len + 1);
			if (fun_error_is_error(key_alloc.error)) {
				Memory val_mem = env_value;
				(void)fun_memory_free(&val_mem);
				return key_alloc.error;
			}
			char *key_copy = (char *)key_alloc.value;
			for (size_t i = 0; i <= key_len; i++)
				key_copy[i] = key[i];
			char *val_copy = env_value;

			boolResult inserted = fun_hashmap_put_if_absent(
				&config->env_map, &key_copy, &val_copy);
			if (fun_error_is_error(inserted.error)) {
				Memory key_mem = key_copy;
				Memory val_mem = val_copy;
				(void)fun_memory_free(&key_mem);
				(void)fun_memory_free(&val_mem);
				return inserted.error;
			}
			if (!inserted.value) {
				Memory key_mem = key_copy;
				Memory val_mem = val_copy;
				(void)fun_memory_free(&key_mem);
				(void)fun_memory_free(&val_mem);
				char *existing = NULL;
				ErrorResult existing_err =
					fun_hashmap_get(&config->env_map, &key, &existing);
				if (fun_error_is_ok(existing_err)) {
					*out_value = existing;
					return ERROR_RESULT_NO_ERROR;
				}
				return ERROR_RESULT_CONFIG_ENV_LOOKUP_FAILED;
			}
			*out_value = val_copy;
			return ERROR_RESULT_NO_ERROR;
		}
	}

	return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;
}

static ErrorResult config_cascade_lookup(Config *config, const char *key,
										 const char **out_value)
{
	*out_value = NULL;
	ErrorResult err = config_cascade_lookup_cli_env(config, key, out_value);
	if (err.code != ERROR_CODE_CONFIG_KEY_NOT_FOUND)
		return err;
	return config_ini_lookup_key(config, key, out_value);
}

/* ------------------------------------------------------------------
 * Application identity resolution (D2)
 * ------------------------------------------------------------------ */

/*
 * Strip directory and a trailing ".exe" (case-insensitive) from argv[0].
 * The length is judged after stripping; the unstripped basename is never
 * clamped to out_size - 1. An empty result means no identity; a stripped
 * basename of at least CONFIG_APP_NAME_MAX bytes is invalid.
 */
static ErrorResult config_identity_from_argv(String arg0, char *out,
											 size_t out_size)
{
	if (!out)
		return ERROR_RESULT_NO_ERROR;
	if (out_size > 0)
		out[0] = '\0';
	if (!arg0 || arg0[0] == '\0' || out_size < 2)
		return ERROR_RESULT_NO_ERROR;

	const char *base = arg0;
	for (const char *p = arg0; *p; p++) {
		if (*p == '/' || *p == '\\')
			base = p + 1;
	}

	size_t len = cfg_strlen(base);
	if (len >= 4) {
		char c0 = base[len - 4];
		char c1 = base[len - 3];
		char c2 = base[len - 2];
		char c3 = base[len - 1];
		if (c0 == '.' && (c1 == 'e' || c1 == 'E') && (c2 == 'x' || c2 == 'X') &&
			(c3 == 'e' || c3 == 'E'))
			len -= 4;
	}
	if (len == 0)
		return ERROR_RESULT_NO_ERROR;
	if (len >= CONFIG_APP_NAME_MAX)
		return ERROR_RESULT_CONFIG_INVALID_APP_NAME;
	if (len + 1 > out_size)
		return ERROR_RESULT_CONFIG_INVALID_APP_NAME;
	for (size_t i = 0; i < len; i++)
		out[i] = base[i];
	out[len] = '\0';
	return ERROR_RESULT_NO_ERROR;
}

/*
 * Resolve the app name when app_name is NULL:
 * FUNDAMENTAL_APP_NAME -> basename(argv[0]) -> no identity.
 * Lookup/allocation errors and overlong names propagate; *out_found is false
 * when there is no identity (out left empty).
 */
static ErrorResult config_resolve_identity(FunConfigEnvLookup env_lookup,
										   int argc, const char **argv,
										   char *out, size_t out_size,
										   bool *out_found)
{
	*out_found = false;
	if (out_size > 0)
		out[0] = '\0';

	char *env_value = NULL;
	bool found = false;
	ErrorResult err = fun_config_env_lookup_value(
		env_lookup, "FUNDAMENTAL_APP_NAME", &env_value, &found);
	if (fun_error_is_error(err))
		return err;
	if (found) {
		size_t len = cfg_strlen(env_value);
		if (len >= CONFIG_APP_NAME_MAX || len + 1 > out_size) {
			Memory mem = env_value;
			(void)fun_memory_free(&mem);
			return ERROR_RESULT_CONFIG_INVALID_APP_NAME;
		}
		if (len > 0) {
			for (size_t i = 0; i <= len; i++)
				out[i] = env_value[i];
			Memory mem = env_value;
			(void)fun_memory_free(&mem);
			*out_found = true;
			return ERROR_RESULT_NO_ERROR;
		}
		/* Empty FUNDAMENTAL_APP_NAME falls through to argv. */
		Memory mem = env_value;
		(void)fun_memory_free(&mem);
	}

	if (argc > 0 && argv && argv[0] && argv[0][0] != '\0') {
		err = config_identity_from_argv(argv[0], out, out_size);
		if (fun_error_is_error(err))
			return err;
		if (out[0] != '\0')
			*out_found = true;
	}
	return ERROR_RESULT_NO_ERROR;
}

/* ------------------------------------------------------------------
 * Async terminal result helpers
 * ------------------------------------------------------------------ */

static AsyncStatus config_result_poll(AsyncResult *result)
{
	return result->status;
}

static AsyncResult config_result_ok(void)
{
	return (AsyncResult){ .poll = config_result_poll,
						  .status = ASYNC_COMPLETED,
						  .error = ERROR_RESULT_NO_ERROR };
}

static AsyncResult config_result_error(ErrorResult error)
{
	return (AsyncResult){ .poll = config_result_poll,
						  .status = fun_error_is_ok(error) ? ASYNC_COMPLETED :
															 ASYNC_ERROR,
						  .error = error };
}

/* ------------------------------------------------------------------
 * INI store (per-entry exact allocations, first-wins duplicates)
 * ------------------------------------------------------------------ */

#ifdef FUN_INI_TEST_SEAMS
static int g_ini_seam_stream_alloc_fail = 0;
static ErrorResult g_ini_seam_stream_alloc_error = { 0 };
static int g_ini_seam_open_fail = 0;
static ErrorResult g_ini_seam_open_error = { 0 };
static int g_ini_seam_stream_read_fail = 0;
static ErrorResult g_ini_seam_stream_read_error = { 0 };
static int g_ini_seam_scan_setup_fail = 0;
static ErrorResult g_ini_seam_scan_setup_error = { 0 };
static int g_ini_seam_scan_read_fail = 0;
static ErrorResult g_ini_seam_scan_read_error = { 0 };
static int g_ini_seam_scan_close_fail = 0;
static ErrorResult g_ini_seam_scan_close_error = { 0 };
static int g_ini_seam_scan_dup_fail[3] = { 0, 0, 0 };
static ErrorResult g_ini_seam_scan_dup_error[3] = { { 0 }, { 0 }, { 0 } };
static int g_ini_seam_entry_fail = 0;
static ErrorResult g_ini_seam_entry_error = { 0 };
static int g_ini_seam_retired_fail = 0;
static ErrorResult g_ini_seam_retired_error = { 0 };
static int g_ini_seam_retired_pairs_fail = 0;
static ErrorResult g_ini_seam_retired_pairs_error = { 0 };
static int g_ini_seam_snapshot_alloc_fail = 0;
static ErrorResult g_ini_seam_snapshot_alloc_error = { 0 };
static int g_ini_seam_snapshot_overflow = 0;
static int g_ini_seam_replacement_fail = 0;
static ErrorResult g_ini_seam_replacement_error = { 0 };
static int g_ini_seam_close_fail = 0;
static int g_ini_seam_close_mode = 0;
static ErrorResult g_ini_seam_close_error = { 0 };
static int g_ini_seam_stamp_fail = 0;
static ErrorResult g_ini_seam_stamp_error = { 0 };
static bool g_ini_stamp_override_active = false;
static ConfigIniChangeStamp g_ini_stamp_seq[64];
static size_t g_ini_stamp_seq_count = 0;
static size_t g_ini_stamp_seq_index = 0;
static ConfigIniChangeStamp g_ini_stamp_seq_final = { 0 };
#endif

#define CONFIG_INI_CHUNK_SIZE 4096u
#define CONFIG_INI_GUARD_MAX_RESTARTS 3u

typedef struct {
	char *key;
	char *value;
} ConfigIniRetiredPair;

typedef struct ConfigIniRetired {
	struct ConfigIniRetired *next;
	size_t count;
	ConfigIniRetiredPair *pairs;
} ConfigIniRetired;

struct ConfigIniStream {
	FileHandle handle;
	bool handle_open;
	FunFileStreamState file_state;
	FunStream stream;
	IniLexer lexer;
	char read_buf[CONFIG_INI_CHUNK_SIZE];
	size_t parsed_bytes;
	bool complete;
	bool absent;
	bool input_end;
	ErrorResult failure;
	ConfigIniChangeStamp stamp;
	bool has_stamp;
	ConfigIniRetired *retired;
};

typedef struct ConfigIniStream ConfigIniStream;

typedef struct {
	unsigned restarts;
} ConfigIniAccess;

#ifdef FUN_INI_TEST_SEAMS
void fun_config_test_reset_ini_seams(void)
{
	g_ini_seam_stream_alloc_fail = 0;
	g_ini_seam_stream_alloc_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_open_fail = 0;
	g_ini_seam_open_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_stream_read_fail = 0;
	g_ini_seam_stream_read_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_scan_setup_fail = 0;
	g_ini_seam_scan_setup_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_scan_read_fail = 0;
	g_ini_seam_scan_read_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_scan_close_fail = 0;
	g_ini_seam_scan_close_error = ERROR_RESULT_NO_ERROR;
	for (int i = 0; i < 3; i++) {
		g_ini_seam_scan_dup_fail[i] = 0;
		g_ini_seam_scan_dup_error[i] = ERROR_RESULT_NO_ERROR;
	}
	g_ini_seam_entry_fail = 0;
	g_ini_seam_entry_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_retired_fail = 0;
	g_ini_seam_retired_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_retired_pairs_fail = 0;
	g_ini_seam_retired_pairs_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_snapshot_alloc_fail = 0;
	g_ini_seam_snapshot_alloc_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_snapshot_overflow = 0;
	g_ini_seam_replacement_fail = 0;
	g_ini_seam_replacement_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_close_fail = 0;
	g_ini_seam_close_mode = 0;
	g_ini_seam_close_error = ERROR_RESULT_NO_ERROR;
	g_ini_seam_stamp_fail = 0;
	g_ini_seam_stamp_error = ERROR_RESULT_NO_ERROR;
	g_ini_stamp_override_active = false;
	g_ini_stamp_seq_count = 0;
	g_ini_stamp_seq_index = 0;
	g_ini_stamp_seq_final = (ConfigIniChangeStamp){ 0 };
}

void fun_config_test_fail_stream_alloc(int fail_count, ErrorResult error)
{
	g_ini_seam_stream_alloc_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_stream_alloc_error = error;
}

void fun_config_test_fail_open(int fail_count, ErrorResult error)
{
	g_ini_seam_open_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_open_error = error;
}

void fun_config_test_fail_stream_read(int fail_count, ErrorResult error)
{
	g_ini_seam_stream_read_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_stream_read_error = error;
}

void fun_config_test_fail_scan_setup(int fail_count, ErrorResult error)
{
	g_ini_seam_scan_setup_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_scan_setup_error = error;
}

void fun_config_test_fail_scan_read(int fail_count, ErrorResult error)
{
	g_ini_seam_scan_read_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_scan_read_error = error;
}

void fun_config_test_fail_scan_close(int fail_count, ErrorResult error)
{
	g_ini_seam_scan_close_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_scan_close_error = error;
}

void fun_config_test_fail_scan_duplicate(int stage, int fail_count,
										 ErrorResult error)
{
	if (stage < 0 || stage > 2)
		return;
	g_ini_seam_scan_dup_fail[stage] = fail_count > 0 ? fail_count : 0;
	g_ini_seam_scan_dup_error[stage] = error;
}

void fun_config_test_fail_entry_alloc(int fail_count, ErrorResult error)
{
	g_ini_seam_entry_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_entry_error = error;
}

void fun_config_test_fail_retired_alloc(int fail_count, ErrorResult error)
{
	g_ini_seam_retired_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_retired_error = error;
}

void fun_config_test_fail_retired_pairs_alloc(int fail_count, ErrorResult error)
{
	g_ini_seam_retired_pairs_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_retired_pairs_error = error;
}

void fun_config_test_fail_snapshot_alloc(int fail_count, ErrorResult error)
{
	g_ini_seam_snapshot_alloc_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_snapshot_alloc_error = error;
}

void fun_config_test_force_snapshot_overflow(int fail_count)
{
	g_ini_seam_snapshot_overflow = fail_count > 0 ? fail_count : 0;
}

void fun_config_test_fail_replacement_map(int fail_count, ErrorResult error)
{
	g_ini_seam_replacement_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_replacement_error = error;
}

void fun_config_test_set_close_failure(int mode, int fail_count,
									   ErrorResult error)
{
	g_ini_seam_close_mode = mode;
	g_ini_seam_close_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_close_error = error;
}

void fun_config_test_set_stamp_sequence(const ConfigIniChangeStamp *stamps,
										size_t count,
										ConfigIniChangeStamp final_stamp)
{
	if (!stamps || count == 0) {
		g_ini_stamp_override_active = false;
		g_ini_stamp_seq_count = 0;
		g_ini_stamp_seq_index = 0;
		return;
	}
	if (count > sizeof(g_ini_stamp_seq) / sizeof(g_ini_stamp_seq[0]))
		count = sizeof(g_ini_stamp_seq) / sizeof(g_ini_stamp_seq[0]);
	for (size_t i = 0; i < count; i++)
		g_ini_stamp_seq[i] = stamps[i];
	g_ini_stamp_seq_count = count;
	g_ini_stamp_seq_index = 0;
	g_ini_stamp_seq_final = final_stamp;
	g_ini_stamp_override_active = true;
}

void fun_config_test_clear_stamp_override(void)
{
	g_ini_stamp_override_active = false;
	g_ini_stamp_seq_count = 0;
	g_ini_stamp_seq_index = 0;
}

void fun_config_test_fail_stamp_query(int fail_count, ErrorResult error)
{
	g_ini_seam_stamp_fail = fail_count > 0 ? fail_count : 0;
	g_ini_seam_stamp_error = error;
}

bool fun_config_test_get_ini_state(const Config *config,
								   ConfigIniTestState *out)
{
	if (!config || !out)
		return false;
	*out = (ConfigIniTestState){ 0 };
	const struct ConfigIniStream *s = config->ini_stream;
	if (!s)
		return true;
	out->has_stream = true;
	out->handle_open = s->handle_open;
	out->has_stamp = s->has_stamp;
	out->stamp = s->stamp;
	out->complete = s->complete;
	out->absent = s->absent;
	out->input_end = s->input_end;
	out->parsed_bytes = s->parsed_bytes;
	out->failure_code = s->failure.code;
	return true;
}
#endif

static ErrorResult config_store_ini_pair(Config *cfg, const char *key,
										 const char *value)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_entry_fail > 0) {
		g_ini_seam_entry_fail--;
		return g_ini_seam_entry_error;
	}
#endif
	size_t key_len = cfg_strlen(key);
	size_t value_len = cfg_strlen(value);

	MemoryResult key_alloc = fun_memory_allocate(key_len + 1);
	if (fun_error_is_error(key_alloc.error))
		return key_alloc.error;
	char *key_copy = (char *)key_alloc.value;
	for (size_t i = 0; i <= key_len; i++)
		key_copy[i] = key[i];

	MemoryResult val_alloc = fun_memory_allocate(value_len + 1);
	if (fun_error_is_error(val_alloc.error)) {
		fun_memory_free(&key_alloc.value);
		return val_alloc.error;
	}
	char *val_copy = (char *)val_alloc.value;
	for (size_t i = 0; i <= value_len; i++)
		val_copy[i] = value[i];

	boolResult inserted =
		fun_hashmap_put_if_absent(&cfg->ini_map, &key_copy, &val_copy);
	if (fun_error_is_error(inserted.error)) {
		fun_memory_free(&key_alloc.value);
		fun_memory_free(&val_alloc.value);
		return inserted.error;
	}
	if (!inserted.value) {
		/* Duplicate key: the first value wins, silently drop the copy. */
		fun_memory_free(&key_alloc.value);
		fun_memory_free(&val_alloc.value);
	}
	return ERROR_RESULT_NO_ERROR;
}

static bool config_ini_key_in_map(Config *cfg, const char *key)
{
	char *val = NULL;
	return fun_error_is_ok(fun_hashmap_get(&cfg->ini_map, &key, &val));
}

static bool config_ini_stamp_equal(const ConfigIniChangeStamp *a,
								   const ConfigIniChangeStamp *b)
{
	return a->size == b->size && a->mtime_sec == b->mtime_sec &&
		   a->mtime_nsec == b->mtime_nsec && a->ctime_sec == b->ctime_sec &&
		   a->ctime_nsec == b->ctime_nsec;
}

static ErrorResult config_ini_query_stamp(ConfigIniStream *s,
										  ConfigIniChangeStamp *out)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_stamp_fail > 0) {
		g_ini_seam_stamp_fail--;
		return g_ini_seam_stamp_error;
	}
	if (g_ini_stamp_override_active) {
		if (g_ini_stamp_seq_index < g_ini_stamp_seq_count) {
			*out = g_ini_stamp_seq[g_ini_stamp_seq_index++];
		} else {
			*out = g_ini_stamp_seq_final;
		}
		return ERROR_RESULT_NO_ERROR;
	}
#endif
	return fun_platform_ini_change_stamp(&s->handle, out);
}

static void config_ini_free_retired(ConfigIniStream *s)
{
	if (!s)
		return;
	while (s->retired) {
		ConfigIniRetired *rec = s->retired;
		s->retired = rec->next;
		if (rec->pairs) {
			for (size_t i = 0; i < rec->count; i++) {
				config_free_buffer(rec->pairs[i].key);
				config_free_buffer(rec->pairs[i].value);
			}
			config_free_buffer((char *)rec->pairs);
		}
		config_free_buffer((char *)rec);
	}
}

static void config_ini_free_stream(ConfigIniStream *s)
{
	if (!s)
		return;
	config_ini_free_retired(s);
	config_free_buffer((char *)s);
}

static ErrorResult config_ini_stream_alloc(Config *cfg, ConfigIniStream **out)
{
	if (out)
		*out = NULL;
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_stream_alloc_fail > 0) {
		g_ini_seam_stream_alloc_fail--;
		return g_ini_seam_stream_alloc_error;
	}
#endif
	MemoryResult mem = fun_memory_allocate(sizeof(ConfigIniStream));
	if (fun_error_is_error(mem.error))
		return mem.error;
	ConfigIniStream *s = (ConfigIniStream *)mem.value;
	*s = (ConfigIniStream){ 0 };
	s->handle.native_handle = -1;
	fun_ini_lexer_init(&s->lexer);
	cfg->ini_stream = s;
	if (out)
		*out = s;
	return ERROR_RESULT_NO_ERROR;
}

typedef struct {
	ConfigIniRetired *rec;
	size_t index;
} ConfigIniRetireWalk;

static bool config_ini_retire_collect(const void *key_slot,
									  const void *value_slot, void *context)
{
	ConfigIniRetireWalk *walk = (ConfigIniRetireWalk *)context;
	if (walk->index < walk->rec->count) {
		walk->rec->pairs[walk->index].key = *(char *const *)key_slot;
		walk->rec->pairs[walk->index].value = *(char *const *)value_slot;
		walk->index++;
	}
	return true;
}

/*
 * Reset the INI cache and parser state for an in-place change. Allocates the
 * retirement record (sized for the old map entry count) and the replacement
 * empty map before detaching or mutating anything; on allocation failure the
 * old cache/handle/stream/stamp state is left intact and the error is not
 * stored sticky.
 */
static ErrorResult
config_ini_perform_reset(Config *cfg, ConfigIniStream *s,
						 const ConfigIniChangeStamp *observed)
{
	size_t count = 0;
	if (cfg->ini_map_valid)
		count = fun_hashmap_size(&cfg->ini_map);

#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_retired_fail > 0) {
		g_ini_seam_retired_fail--;
		return g_ini_seam_retired_error;
	}
#endif
	MemoryResult rec_mem = fun_memory_allocate(sizeof(ConfigIniRetired));
	if (fun_error_is_error(rec_mem.error))
		return rec_mem.error;
	ConfigIniRetired *rec = (ConfigIniRetired *)rec_mem.value;
	*rec = (ConfigIniRetired){ 0 };
	rec->count = count;
	if (count > 0) {
		if (count > SIZE_MAX / sizeof(ConfigIniRetiredPair)) {
			config_free_buffer((char *)rec);
			return ERROR_RESULT_MEMORY_ALLOCATION_FAILED;
		}
#ifdef FUN_INI_TEST_SEAMS
		if (g_ini_seam_retired_pairs_fail > 0) {
			g_ini_seam_retired_pairs_fail--;
			config_free_buffer((char *)rec);
			return g_ini_seam_retired_pairs_error;
		}
#endif
		MemoryResult pairs_mem =
			fun_memory_allocate(count * sizeof(ConfigIniRetiredPair));
		if (fun_error_is_error(pairs_mem.error)) {
			config_free_buffer((char *)rec);
			return pairs_mem.error;
		}
		rec->pairs = (ConfigIniRetiredPair *)pairs_mem.value;
		for (size_t i = 0; i < count; i++) {
			rec->pairs[i].key = NULL;
			rec->pairs[i].value = NULL;
		}
	}

#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_replacement_fail > 0) {
		g_ini_seam_replacement_fail--;
		config_free_buffer((char *)rec->pairs);
		config_free_buffer((char *)rec);
		return g_ini_seam_replacement_error;
	}
#endif
	HashMapResult replacement = config_create_map();
	if (fun_error_is_error(replacement.error)) {
		config_free_buffer((char *)rec->pairs);
		config_free_buffer((char *)rec);
		return replacement.error;
	}

	if (count > 0) {
		ConfigIniRetireWalk walk = { rec, 0 };
		(void)fun_hashmap_for_each(&cfg->ini_map, config_ini_retire_collect,
								   &walk);
	}
	rec->next = s->retired;
	s->retired = rec;

	HashMap old_map = cfg->ini_map;
	cfg->ini_map = replacement.value;
	cfg->ini_map_valid = true;
	(void)fun_hashmap_destroy(&old_map);

	fun_ini_lexer_init(&s->lexer);
	s->parsed_bytes = 0;
	s->complete = false;
	s->absent = false;
	s->input_end = false;
	s->failure = ERROR_RESULT_NO_ERROR;
	s->file_state.offset = 0;
	s->stamp = *observed;
	s->has_stamp = true;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_guard_verify(Config *cfg, ConfigIniStream *s,
										   ConfigIniAccess *access,
										   bool *out_reset)
{
	*out_reset = false;
	if (!s->handle_open || !s->has_stamp)
		return ERROR_RESULT_NO_ERROR;

	ConfigIniChangeStamp observed;
	ErrorResult query_err = config_ini_query_stamp(s, &observed);
	if (fun_error_is_error(query_err)) {
		s->failure = query_err;
		return query_err;
	}
	if (config_ini_stamp_equal(&s->stamp, &observed)) {
		s->stamp = observed;
		return ERROR_RESULT_NO_ERROR;
	}
	if (access->restarts >= CONFIG_INI_GUARD_MAX_RESTARTS) {
		s->stamp = observed;
		s->has_stamp = true;
		s->failure = ERROR_RESULT_FILE_IO_FAILED;
		return s->failure;
	}
	ErrorResult reset_err = config_ini_perform_reset(cfg, s, &observed);
	if (fun_error_is_error(reset_err))
		return reset_err; /* not sticky; old state intact */
	access->restarts++;
	*out_reset = true;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_open_if_needed(Config *cfg, ConfigIniStream *s)
{
	if (s->handle_open || s->complete)
		return ERROR_RESULT_NO_ERROR;
	if (!cfg->ini_path_valid) {
		s->complete = true;
		s->absent = true;
		return ERROR_RESULT_NO_ERROR;
	}

	ErrorResult open_err = ERROR_RESULT_NO_ERROR;
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_open_fail > 0) {
		g_ini_seam_open_fail--;
		open_err = g_ini_seam_open_error;
	} else
#endif
	{
		open_err =
			fun_async_await_result(fun_file_open(&s->handle, cfg->ini_path_buf,
												 FUN_FILE_READ, FILE_MODE_AUTO),
								   -1);
	}
	if (fun_error_is_error(open_err)) {
		if (open_err.code == ERROR_CODE_FILE_NOT_FOUND ||
			open_err.code == ERROR_CODE_PATH_INVALID ||
			open_err.code == ERROR_CODE_FILE_NOT_REGULAR) {
			s->complete = true;
			s->absent = true;
			s->handle_open = false;
			return ERROR_RESULT_NO_ERROR;
		}
		s->failure = open_err;
		return open_err;
	}

	s->handle_open = s->handle.is_open;
	ErrorResult stream_err = fun_async_await_result(
		fun_stream_from_file(&s->file_state, &s->handle, &s->stream), -1);
	if (fun_error_is_error(stream_err)) {
		(void)fun_async_await_result(fun_file_close(&s->handle), -1);
		s->handle_open = s->handle.is_open;
		s->failure = stream_err;
		return stream_err;
	}

	ConfigIniChangeStamp observed;
	ErrorResult stamp_err = config_ini_query_stamp(s, &observed);
	if (fun_error_is_error(stamp_err)) {
		s->has_stamp = false;
		s->failure = stamp_err;
		return stamp_err;
	}
	s->stamp = observed;
	s->has_stamp = true;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_stream_read(ConfigIniStream *s, size_t *got)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_stream_read_fail > 0) {
		g_ini_seam_stream_read_fail--;
		*got = 0;
		return g_ini_seam_stream_read_error;
	}
#endif
	return fun_async_await_result(
		fun_stream_read(&s->stream, s->read_buf, sizeof(s->read_buf), got), -1);
}

/*
 * Pump the incremental lexer through resumable 4 KiB chunks. wait_key == NULL
 * drains to complete; otherwise pumping stops as soon as wait_key is stored.
 * A sticky failure is stored on stream->failure (except guard-reset
 * allocation failures, which return without mutating state).
 */
static ErrorResult config_ini_pump(Config *cfg, ConfigIniStream *s,
								   ConfigIniAccess *access,
								   const char *wait_key)
{
	for (;;) {
		const char *key = NULL;
		const char *value = NULL;
		while (ini_lexer_next(&s->lexer, &key, &value)) {
			ErrorResult store_err = config_store_ini_pair(cfg, key, value);
			if (fun_error_is_error(store_err)) {
				s->failure = store_err;
				return store_err;
			}
			if (wait_key && config_ini_key_in_map(cfg, wait_key))
				return ERROR_RESULT_NO_ERROR;
		}

		if (s->complete)
			return ERROR_RESULT_NO_ERROR;

		if (s->input_end) {
			/* Final flush yields at most the unterminated last line.
			 * Only mark the stream complete after every flushed pair is
			 * stored, so a failed final store leaves complete false and a
			 * later write/reset can reopen and retry. */
			fun_ini_lexer_finish(&s->lexer);
			while (ini_lexer_next(&s->lexer, &key, &value)) {
				ErrorResult store_err = config_store_ini_pair(cfg, key, value);
				if (fun_error_is_error(store_err)) {
					s->failure = store_err;
					return store_err;
				}
			}
			s->complete = true;
			return ERROR_RESULT_NO_ERROR;
		}

		bool reset = false;
		ErrorResult guard_err = config_ini_guard_verify(cfg, s, access, &reset);
		if (fun_error_is_error(guard_err))
			return guard_err;
		if (reset)
			continue;

		size_t got = 0;
		ErrorResult read_err = config_ini_stream_read(s, &got);
		if (fun_error_is_error(read_err)) {
			s->failure = read_err;
			return read_err;
		}
		if (got == 0) {
			s->input_end = true;
			continue;
		}

		guard_err = config_ini_guard_verify(cfg, s, access, &reset);
		if (fun_error_is_error(guard_err))
			return guard_err;
		if (reset)
			continue;

		size_t remaining = CONFIG_INI_MAX_BYTES - s->parsed_bytes;
		size_t take = got < remaining ? got : remaining;
		s->parsed_bytes += take;
		if (take < got || s->parsed_bytes >= CONFIG_INI_MAX_BYTES)
			s->input_end = true;
		fun_ini_lexer_begin_chunk(&s->lexer, s->read_buf, take);
	}
}

/* ------------------------------------------------------------------
 * Lazy INI accessor helpers (lookup, drain, close, invalidation)
 * ------------------------------------------------------------------ */

static ErrorResult config_ini_lookup_key(Config *config, const char *key,
										 const char **out_value)
{
	*out_value = NULL;
	if (!config->ini_map_valid)
		return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;

	ConfigIniStream *s = config->ini_stream;
	if (!s) {
		char *val = NULL;
		ErrorResult get = fun_hashmap_get(&config->ini_map, &key, &val);
		if (fun_error_is_ok(get)) {
			*out_value = val;
			return ERROR_RESULT_NO_ERROR;
		}
		if (get.code != ERROR_CODE_KEY_NOT_FOUND)
			return get;
		if (!config->ini_path_valid)
			return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;
		ErrorResult alloc_err = config_ini_stream_alloc(config, &s);
		if (fun_error_is_error(alloc_err))
			return alloc_err;
	}

	ConfigIniAccess access = { 0 };
	bool reset = false;
	ErrorResult guard_err = config_ini_guard_verify(config, s, &access, &reset);
	if (fun_error_is_error(guard_err))
		return guard_err;

	char *val = NULL;
	ErrorResult get = fun_hashmap_get(&config->ini_map, &key, &val);
	if (fun_error_is_ok(get)) {
		*out_value = val;
		return ERROR_RESULT_NO_ERROR;
	}
	if (get.code != ERROR_CODE_KEY_NOT_FOUND)
		return get;

	if (fun_error_is_error(s->failure))
		return s->failure;
	if (s->complete)
		return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;

	ErrorResult open_err = config_ini_open_if_needed(config, s);
	if (fun_error_is_error(open_err))
		return open_err;
	if (s->complete)
		return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;

	ErrorResult pump_err = config_ini_pump(config, s, &access, key);
	if (fun_error_is_error(pump_err))
		return pump_err;

	get = fun_hashmap_get(&config->ini_map, &key, &val);
	if (fun_error_is_ok(get)) {
		*out_value = val;
		return ERROR_RESULT_NO_ERROR;
	}
	if (get.code == ERROR_CODE_KEY_NOT_FOUND)
		return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;
	return get;
}

static ErrorResult config_ini_drain(Config *config)
{
	if (!config->ini_map_valid)
		return ERROR_RESULT_NO_ERROR;

	ConfigIniStream *s = config->ini_stream;
	if (!s) {
		if (!config->ini_path_valid)
			return ERROR_RESULT_NO_ERROR;
		ErrorResult alloc_err = config_ini_stream_alloc(config, &s);
		if (fun_error_is_error(alloc_err))
			return alloc_err;
	}

	ConfigIniAccess access = { 0 };
	bool reset = false;
	ErrorResult guard_err = config_ini_guard_verify(config, s, &access, &reset);
	if (fun_error_is_error(guard_err))
		return guard_err;

	if (fun_error_is_error(s->failure))
		return s->failure;

	if (!s->complete) {
		ErrorResult open_err = config_ini_open_if_needed(config, s);
		if (fun_error_is_error(open_err))
			return open_err;
		if (fun_error_is_error(s->failure))
			return s->failure;
		if (!s->complete) {
			ErrorResult pump_err = config_ini_pump(config, s, &access, NULL);
			if (fun_error_is_error(pump_err))
				return pump_err;
			if (fun_error_is_error(s->failure))
				return s->failure;
		}
	}
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_close_stream(ConfigIniStream *s)
{
	if (!s || !s->handle_open)
		return ERROR_RESULT_NO_ERROR;
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_close_fail > 0) {
		g_ini_seam_close_fail--;
		int mode = g_ini_seam_close_mode;
		ErrorResult seam_error = g_ini_seam_close_error;
		if (mode == 1) {
			s->handle_open = s->handle.is_open;
			return seam_error;
		}
		if (mode == 2) {
			(void)fun_async_await_result(fun_file_close(&s->handle), -1);
			s->handle_open = s->handle.is_open;
			return seam_error;
		}
	}
#endif
	ErrorResult err = fun_async_await_result(fun_file_close(&s->handle), -1);
	s->handle_open = s->handle.is_open;
	return err;
}

static void config_ini_reset_incomplete_stream(ConfigIniStream *s)
{
	fun_ini_lexer_init(&s->lexer);
	s->parsed_bytes = 0;
	s->file_state.offset = 0;
	s->complete = false;
	s->absent = false;
	s->input_end = false;
	s->has_stamp = false;
	s->stamp = (ConfigIniChangeStamp){ 0 };
	s->failure = ERROR_RESULT_NO_ERROR;
}

/* ------------------------------------------------------------------
 * Line-numbered INI scanner and validation helper
 *
 * Independent read-only streaming pass: never opens at init, never reads or
 * mutates ConfigIniStream (cache, sticky failure, handle, retired pointers).
 * ------------------------------------------------------------------ */

typedef struct {
	FunConfigIniIssueFn each;
	void *context;
	size_t issues;
} ConfigIniValidateCtx;

static ErrorResult config_ini_scan_setup_stream(FunFileStreamState *state,
												FileHandle *handle,
												FunStream *stream)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_scan_setup_fail > 0) {
		g_ini_seam_scan_setup_fail--;
		return g_ini_seam_scan_setup_error;
	}
#endif
	return fun_async_await_result(fun_stream_from_file(state, handle, stream),
								  -1);
}

static ErrorResult config_ini_scan_read_chunk(FunStream *stream, void *buffer,
											  size_t capacity, size_t *got)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_scan_read_fail > 0) {
		g_ini_seam_scan_read_fail--;
		*got = 0;
		return g_ini_seam_scan_read_error;
	}
#endif
	return fun_async_await_result(
		fun_stream_read(stream, buffer, capacity, got), -1);
}

static ErrorResult config_ini_scan_close_handle(FileHandle *handle)
{
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_scan_close_fail > 0) {
		g_ini_seam_scan_close_fail--;
		ErrorResult seam_error = g_ini_seam_scan_close_error;
		(void)fun_async_await_result(fun_file_close(handle), -1);
		return seam_error;
	}
#endif
	return fun_async_await_result(fun_file_close(handle), -1);
}

static bool config_ini_scan_free_key(const void *key_slot,
									 const void *value_slot, void *context)
{
	(void)value_slot;
	(void)context;
	char *key = *(char *const *)key_slot;
	if (key) {
		Memory mem = key;
		(void)fun_memory_free(&mem);
	}
	return true;
}

/*
 * Record one ENTRY key in the scan-local duplicate set. Returns true with
 * duplicate set when the key was already seen; false with duplicate clear on
 * first occurrence. Error results propagate unchanged (including
 * ERROR_CODE_HASHMAP_FULL from map insertion).
 */
static ErrorResult config_ini_scan_seen_has(HashMap *seen, bool *created,
											const char *key,
											bool *out_duplicate)
{
	*out_duplicate = false;
	if (!*created) {
#ifdef FUN_INI_TEST_SEAMS
		if (g_ini_seam_scan_dup_fail[0] > 0) {
			g_ini_seam_scan_dup_fail[0]--;
			return g_ini_seam_scan_dup_error[0];
		}
#endif
		HashMapResult created_map = fun_hashmap_create(
			sizeof(char *), sizeof(char *), 0, config_map_hash_string,
			config_map_equals_string);
		if (fun_error_is_error(created_map.error))
			return created_map.error;
		*seen = created_map.value;
		*created = true;
	}

	size_t key_len = cfg_strlen(key);
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_scan_dup_fail[1] > 0) {
		g_ini_seam_scan_dup_fail[1]--;
		return g_ini_seam_scan_dup_error[1];
	}
#endif
	MemoryResult key_mem = fun_memory_allocate(key_len + 1);
	if (fun_error_is_error(key_mem.error))
		return key_mem.error;
	char *copy = (char *)key_mem.value;
	if (!copy)
		return ERROR_RESULT_MEMORY_ALLOCATION_FAILED;
	for (size_t i = 0; i <= key_len; i++)
		copy[i] = key[i];

#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_scan_dup_fail[2] > 0) {
		g_ini_seam_scan_dup_fail[2]--;
		Memory mem = copy;
		(void)fun_memory_free(&mem);
		return g_ini_seam_scan_dup_error[2];
	}
#endif
	char *dummy = NULL;
	boolResult inserted = fun_hashmap_put_if_absent(seen, &copy, &dummy);
	if (fun_error_is_error(inserted.error)) {
		Memory mem = copy;
		(void)fun_memory_free(&mem);
		return inserted.error;
	}
	if (!inserted.value) {
		Memory mem = copy;
		(void)fun_memory_free(&mem);
		*out_duplicate = true;
	}
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult config_ini_scan_engine(Config *config,
										  FunConfigIniLineFn each,
										  void *context, size_t *out_count)
{
	*out_count = 0;
	if (!config->ini_path_valid)
		return ERROR_RESULT_NO_ERROR;

	FileHandle handle = { 0 };
	ErrorResult open_err =
		fun_async_await_result(fun_file_open(&handle, config->ini_path_buf,
											 FUN_FILE_READ, FILE_MODE_AUTO),
							   -1);
	if (fun_error_is_error(open_err)) {
		if (open_err.code == ERROR_CODE_FILE_NOT_FOUND ||
			open_err.code == ERROR_CODE_PATH_INVALID ||
			open_err.code == ERROR_CODE_FILE_NOT_REGULAR)
			return ERROR_RESULT_NO_ERROR;
		return open_err;
	}

	FunFileStreamState file_state = { 0 };
	FunStream stream = { 0 };
	ErrorResult failure =
		config_ini_scan_setup_stream(&file_state, &handle, &stream);
	if (fun_error_is_error(failure)) {
		(void)config_ini_scan_close_handle(&handle);
		return failure;
	}

	HashMap seen = { 0 };
	bool seen_created = false;
	IniLexer lexer;
	fun_ini_lexer_init(&lexer);
	char read_buf[CONFIG_INI_CHUNK_SIZE];
	size_t parsed_bytes = 0;
	size_t count = 0;
	bool input_end = false;
	bool finish_sent = false;

	for (;;) {
		FunConfigIniLine line;
		IniLexStatus status = ini_lexer_next_record(&lexer, &line);
		if (status == INI_LEX_END)
			break;
		if (status == INI_LEX_NEED_INPUT) {
			if (input_end) {
				if (!finish_sent) {
					fun_ini_lexer_finish(&lexer);
					finish_sent = true;
					continue;
				}
				break;
			}
			size_t got = 0;
			ErrorResult read_err = config_ini_scan_read_chunk(
				&stream, read_buf, sizeof(read_buf), &got);
			if (fun_error_is_error(read_err)) {
				failure = read_err;
				break;
			}
			if (got > sizeof(read_buf))
				got = sizeof(read_buf);
			if (got == 0) {
				input_end = true;
				continue;
			}
			size_t remaining = CONFIG_INI_MAX_BYTES - parsed_bytes;
			size_t take = got < remaining ? got : remaining;
			parsed_bytes += take;
			if (take < got || parsed_bytes >= CONFIG_INI_MAX_BYTES)
				input_end = true;
			fun_ini_lexer_begin_chunk(&lexer, read_buf, take);
			continue;
		}

		line.duplicate = false;
		if (line.kind == FUN_CONFIG_INI_RECORD_ENTRY) {
			ErrorResult dup_err = config_ini_scan_seen_has(
				&seen, &seen_created, line.key, &line.duplicate);
			if (fun_error_is_error(dup_err)) {
				failure = dup_err;
				break;
			}
		}
		count++;
		if (!each(&line, context))
			break;
	}

	ErrorResult close_err = config_ini_scan_close_handle(&handle);
	if (fun_error_is_ok(failure))
		failure = close_err;
	if (seen_created) {
		(void)fun_hashmap_for_each(&seen, config_ini_scan_free_key, NULL);
		(void)fun_hashmap_destroy(&seen);
	}
	*out_count = count;
	return failure;
}

size_tResult fun_config_for_each_ini_line(Config *config,
										  FunConfigIniLineFn each,
										  void *context)
{
	size_tResult result;
	result.value = 0;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !each) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	size_t count = 0;
	result.error = config_ini_scan_engine(config, each, context, &count);
	result.value = count;
	return result;
}

static bool config_ini_validate_collect(const FunConfigIniLine *line,
										void *context)
{
	ConfigIniValidateCtx *ctx = (ConfigIniValidateCtx *)context;
	FunConfigIniIssue issue;
	issue.line = line->line;
	issue.key = NULL;

	if (line->kind == FUN_CONFIG_INI_RECORD_ENTRY) {
		if (!line->duplicate)
			return true;
		issue.kind = FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY;
		issue.key = line->key;
	} else {
		switch (line->reason) {
		case FUN_CONFIG_INI_IGNORED_MALFORMED:
			issue.kind = FUN_CONFIG_INI_ISSUE_MALFORMED_LINE;
			break;
		case FUN_CONFIG_INI_IGNORED_EMPTY_KEY:
			issue.kind = FUN_CONFIG_INI_ISSUE_EMPTY_KEY;
			break;
		case FUN_CONFIG_INI_IGNORED_KEY_TOO_LONG:
			issue.kind = FUN_CONFIG_INI_ISSUE_KEY_TOO_LONG;
			break;
		case FUN_CONFIG_INI_IGNORED_VALUE_TOO_LONG:
			issue.kind = FUN_CONFIG_INI_ISSUE_VALUE_TOO_LONG;
			break;
		case FUN_CONFIG_INI_IGNORED_LINE_TOO_LONG:
			issue.kind = FUN_CONFIG_INI_ISSUE_LINE_TOO_LONG;
			break;
		case FUN_CONFIG_INI_IGNORED_BLANK:
		case FUN_CONFIG_INI_IGNORED_COMMENT:
		default:
			return true;
		}
	}

	ctx->issues++;
	return ctx->each(&issue, ctx->context);
}

size_tResult fun_config_validate_ini(Config *config, FunConfigIniIssueFn each,
									 void *context)
{
	size_tResult result;
	result.value = 0;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !each) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	ConfigIniValidateCtx ctx = { each, context, 0 };
	size_t records = 0;
	result.error = config_ini_scan_engine(config, config_ini_validate_collect,
										  &ctx, &records);
	result.value = ctx.issues;
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_init / fun_config_init_with_ops
 * ------------------------------------------------------------------ */

static bool config_production_get_exe_dir(char *out_dir, size_t buf_size,
										  void *context)
{
	(void)context;
	return fun_platform_get_executable_dir(out_dir, buf_size) == 0;
}

static ErrorResult config_production_cli_parse(int argc, const char **argv,
											   HashMap *out_pairs,
											   void *context)
{
	(void)context;
	return fun_cli_parse_args(argc, argv, out_pairs);
}

AsyncResult fun_config_init_with_ops(Config *config, String app_name, int argc,
									 const char **argv, FunConfigInitOps ops)
{
	if (!config)
		return config_result_error(ERROR_RESULT_NULL_POINTER);

	*config = (Config){ 0 };
	if (config == &g_config)
		g_config_initialized = false;

	if (app_name) {
		size_t app_name_len = cfg_strlen(app_name);
		if (app_name_len == 0 || app_name_len >= CONFIG_APP_NAME_MAX)
			return config_result_error(ERROR_RESULT_CONFIG_INVALID_APP_NAME);
	}

	/* Resolve identity only when app_name is NULL. */
	char resolved_name[CONFIG_APP_NAME_MAX];
	resolved_name[0] = '\0';
	bool has_identity = false;
	const char *effective_name = app_name;
	if (!app_name) {
		ErrorResult identity_error =
			config_resolve_identity(ops.env_lookup, argc, argv, resolved_name,
									sizeof(resolved_name), &has_identity);
		if (fun_error_is_error(identity_error))
			return config_result_error(identity_error);
		effective_name = resolved_name;
	} else {
		has_identity = true;
	}

	if (has_identity)
		cfg_strncpy(config->app_name_buf, effective_name, CONFIG_APP_NAME_MAX);

	Config *cfg = config;
	ErrorResult error = ERROR_RESULT_NO_ERROR;

	/* Create CLI map */
	HashMapResult cli_hm = config_create_map();
	if (fun_error_is_error(cli_hm.error)) {
		error = cli_hm.error;
		goto fail;
	}
	cfg->cli_map = cli_hm.value;
	cfg->cli_map_valid = true;

	/* Create INI map */
	HashMapResult ini_hm = config_create_map();
	if (fun_error_is_error(ini_hm.error)) {
		error = ini_hm.error;
		goto fail;
	}
	cfg->ini_map = ini_hm.value;
	cfg->ini_map_valid = true;

	/* Create env map */
	HashMapResult env_hm = config_create_map();
	if (fun_error_is_error(env_hm.error)) {
		error = env_hm.error;
		goto fail;
	}
	cfg->env_map = env_hm.value;
	cfg->env_map_valid = true;

	/* Parse CLI arguments. CLI values live only in cli_map: INI enumeration
	 * deliberately reads ini_map, so --config: overrides are never visited. */
	if (argc > 0 && argv) {
		if (!ops.cli_parse) {
			error = ERROR_RESULT_NULL_POINTER;
			goto fail;
		}
		error = ops.cli_parse(argc, argv, &cfg->cli_map, ops.cli_context);
		if (fun_error_is_error(error))
			goto fail;
	}

	/* Load the INI file only when an identity was resolved and the portable
	 * path limits allow it. */
	if (has_identity) {
		char exe_dir[CONFIG_PATH_MAX];
		bool have_exe_dir = false;
		if (ops.get_exe_dir) {
			have_exe_dir =
				ops.get_exe_dir(exe_dir, sizeof(exe_dir), ops.exe_dir_context);
		} else {
			have_exe_dir =
				config_production_get_exe_dir(exe_dir, sizeof(exe_dir), NULL);
		}

		if (have_exe_dir) {
			size_t dir_len = cfg_strlen(exe_dir);
			size_t app_len = cfg_strlen(effective_name);
			size_t filename_len = app_len + 4;
			size_t sep = 0;
			if (dir_len > 0 && exe_dir[dir_len - 1] != '/' &&
				exe_dir[dir_len - 1] != '\\')
				sep = 1;
			size_t raw_len = dir_len + sep + filename_len;

			bool ini_path_allowed =
				dir_len > 0 && filename_len <= CONFIG_INI_FILENAME_MAX &&
				raw_len < CONFIG_INI_PATH_MAX &&
				cfg_app_name_is_single_component(effective_name);

			if (ini_path_allowed) {
				/* Build INI filename: {app_name}.ini */
				char ini_filename[CONFIG_INI_FILENAME_MAX + 1];
				for (size_t i = 0; i < app_len; i++)
					ini_filename[i] = effective_name[i];
				ini_filename[app_len] = '.';
				ini_filename[app_len + 1] = 'i';
				ini_filename[app_len + 2] = 'n';
				ini_filename[app_len + 3] = 'i';
				ini_filename[app_len + 4] = '\0';

				/* Build exe_dir Path. Every conversion is bounded by the
				 * Path's capacity, so the array size is the true limit and the
				 * assertion keeps the field and the array from drifting
				 * apart. */
				char exe_dir_buf[CONFIG_PATH_MAX];
				const char *exe_dir_comps[FUN_PATH_MAX_COMPONENTS];
				_Static_assert(
					sizeof(exe_dir_comps) / sizeof(exe_dir_comps[0]) ==
						FUN_PATH_MAX_COMPONENTS,
					"exe_dir_comps must match FUN_PATH_MAX_COMPONENTS");
				Path exe_dir_path = { exe_dir_comps, 0, false,
									  FUN_PATH_MAX_COMPONENTS, NULL };
				ErrorResult exe_dir_err = fun_path_from_cstr(
					exe_dir, exe_dir_buf, sizeof(exe_dir_buf), &exe_dir_path);

				/* Join exe_dir + ini_filename -> full ini Path */
				const char *ini_comp[] = { ini_filename };
				Path ini_file_path = { ini_comp, 1, false, 1, NULL };
				const char *joined_comps[FUN_PATH_MAX_COMPONENTS + 1];
				_Static_assert(
					sizeof(joined_comps) / sizeof(joined_comps[0]) ==
						FUN_PATH_MAX_COMPONENTS + 1,
					"joined_comps must match FUN_PATH_MAX_COMPONENTS + 1");
				Path joined_path = { joined_comps, 0, false,
									 FUN_PATH_MAX_COMPONENTS + 1, NULL };
				ErrorResult join_err =
					fun_path_join(exe_dir_path, ini_file_path, &joined_path);

				/* Convert to string for the handle open. A path that could
				 * not be built is treated as "no INI source" rather than
				 * truncated. */
				char ini_path[CONFIG_PATH_MAX];
				ini_path[0] = '\0';
				ErrorResult path_err = ERROR_RESULT_NO_ERROR;
				if (fun_error_is_ok(exe_dir_err) && fun_error_is_ok(join_err))
					path_err = fun_path_to_string(joined_path, ini_path,
												  sizeof(ini_path));

				if (fun_error_is_ok(path_err) && ini_path[0] != '\0') {
					cfg_strncpy(cfg->ini_path_buf, ini_path, CONFIG_PATH_MAX);
					cfg->ini_path_valid = true;
				}
			}
		}
	}

	if (config == &g_config)
		g_config_initialized = true;
	return config_result_ok();

fail:
	fun_config_destroy(config);
	*config = (Config){ 0 };
	return config_result_error(error);
}

AsyncResult fun_config_init(Config *config, String app_name, int argc,
							const char **argv)
{
	FunConfigInitOps ops = { 0 };
	ops.env_lookup = config_production_env_lookup();
	ops.cli_parse = config_production_cli_parse;
	return fun_config_init_with_ops(config, app_name, argc, argv, ops);
}

/* ------------------------------------------------------------------
 * fun_config_get_string (tasks 21, 2.8)
 * ------------------------------------------------------------------ */
StringResult fun_config_get_string(Config *config, String key)
{
	StringResult result;
	result.value = NULL;

	if (!config || !key) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	const char *val = NULL;
	result.error = config_cascade_lookup(config, key, &val);
	if (fun_error_is_error(result.error))
		return result;

	result.value = val;
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_get_int (tasks 22, 2.9)
 * ------------------------------------------------------------------ */
int64_tResult fun_config_get_int(Config *config, String key)
{
	int64_tResult result;
	result.value = 0;

	if (!config || !key) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	const char *val = NULL;
	result.error = config_cascade_lookup(config, key, &val);
	if (fun_error_is_error(result.error))
		return result;

	int64_t parsed = 0;
	result.error = fun_parse_int(val, &parsed);
	if (fun_error_is_ok(result.error))
		result.value = parsed;
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_get_bool (tasks 23, 2.10)
 * ------------------------------------------------------------------ */
boolResult fun_config_get_bool(Config *config, String key)
{
	boolResult result;
	result.value = false;

	if (!config || !key) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	const char *val = NULL;
	result.error = config_cascade_lookup(config, key, &val);
	if (fun_error_is_error(result.error))
		return result;

	bool parsed = false;
	result.error = fun_parse_bool(val, &parsed);
	if (fun_error_is_ok(result.error))
		result.value = parsed;
	return result;
}

/* ------------------------------------------------------------------
 * get_or_default wrappers (tasks 24, 2.11)
 * ------------------------------------------------------------------ */
StringResult fun_config_get_string_or_default(Config *config, String key,
											  String default_value)
{
	StringResult result = fun_config_get_string(config, key);
	if (result.error.code == ERROR_CODE_CONFIG_KEY_NOT_FOUND) {
		result.value = default_value;
		result.error = ERROR_RESULT_NO_ERROR;
	}
	return result;
}

int64_tResult fun_config_get_int_or_default(Config *config, String key,
											int64_t default_value)
{
	int64_tResult result = fun_config_get_int(config, key);
	if (result.error.code == ERROR_CODE_CONFIG_KEY_NOT_FOUND) {
		result.value = default_value;
		result.error = ERROR_RESULT_NO_ERROR;
	}
	return result;
}

boolResult fun_config_get_bool_or_default(Config *config, String key,
										  bool default_value)
{
	boolResult result = fun_config_get_bool(config, key);
	if (result.error.code == ERROR_CODE_CONFIG_KEY_NOT_FOUND) {
		result.value = default_value;
		result.error = ERROR_RESULT_NO_ERROR;
	}
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_has (tasks 25, 2.12)
 * ------------------------------------------------------------------ */
boolResult fun_config_has(Config *config, String key)
{
	boolResult result;
	result.error = ERROR_RESULT_NO_ERROR;
	result.value = false;

	if (!config || !key) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	const char *val = NULL;
	ErrorResult err = config_cascade_lookup_cli_env(config, key, &val);
	if (fun_error_is_ok(err)) {
		result.value = true;
		return result;
	}
	if (err.code != ERROR_CODE_CONFIG_KEY_NOT_FOUND) {
		result.error = err;
		return result;
	}

	ErrorResult drain_err = config_ini_drain(config);
	if (fun_error_is_error(drain_err)) {
		result.error = drain_err;
		return result;
	}
	if (config->ini_map_valid) {
		char *ini_val = NULL;
		ErrorResult get = fun_hashmap_get(&config->ini_map, &key, &ini_val);
		if (fun_error_is_ok(get)) {
			result.value = true;
		} else if (get.code != ERROR_CODE_KEY_NOT_FOUND) {
			result.error = get;
		}
	}
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_set_ini
 * ------------------------------------------------------------------ */

/* The INI file is one path component next to the executable. A name carrying
 * a separator or a drive/stream marker must never become a read or write
 * target. */
static bool cfg_app_name_is_single_component(const char *app_name)
{
	if (!app_name || app_name[0] == '\0')
		return false;

	for (size_t i = 0; app_name[i]; i++) {
		char c = app_name[i];
		if (c == '/' || c == '\\' || c == ':')
			return false;
	}
	return true;
}

static boolResult config_ini_invalidate_after_write(ConfigIniStream *s,
													bool writer_value)
{
	boolResult result;
	result.value = false;
	result.error = ERROR_RESULT_NO_ERROR;

	ErrorResult close_err = ERROR_RESULT_NO_ERROR;
	if (s->handle_open) {
		close_err = config_ini_close_stream(s);
		if (fun_error_is_error(close_err) && s->handle_open) {
			/* Fail-leaving-open: abort invalidation, sticky close error. */
			s->failure = close_err;
			result.error = close_err;
			return result;
		}
	}

	/* Normal invalidation (close success, no open handle, or close after
	 * resetting the handle closed). */
	if (s->complete) {
		/* Complete/absent cache stays complete; drop sticky only. */
		s->failure = ERROR_RESULT_NO_ERROR;
	} else {
		/* Cached pairs stay stale/first-wins; reset parser/stream state so
		 * the next miss reopens the post-write path from byte 0. */
		config_ini_reset_incomplete_stream(s);
	}

	if (fun_error_is_error(close_err)) {
		result.error = close_err;
		result.value = false;
		return result;
	}
	result.value = writer_value;
	return result;
}

boolResult fun_config_set_ini(Config *config, String key, String value)
{
	boolResult result = fun_config_set_ini_with_ops(
		config, key, value, fun_ini_platform_default_ops());
	if (fun_error_is_error(result.error) || !config || !config->ini_stream)
		return result;
	return config_ini_invalidate_after_write(config->ini_stream, result.value);
}

boolResult fun_config_remove_ini(Config *config, String key)
{
	boolResult result = fun_config_remove_ini_with_ops(
		config, key, fun_ini_platform_default_ops());
	if (fun_error_is_error(result.error) || !config || !config->ini_stream)
		return result;
	return config_ini_invalidate_after_write(config->ini_stream, result.value);
}

/* ------------------------------------------------------------------
 * fun_config_for_each_ini
 * ------------------------------------------------------------------ */

typedef struct {
	FunConfigIniEachFn each;
	void *context;
	size_t visited;
} ConfigIniWalk;

typedef struct {
	const char *key;
	const char *value;
} ConfigIniSnapshotPair;

typedef struct {
	ConfigIniSnapshotPair *pairs;
	size_t capacity;
	size_t count;
} ConfigIniSnapshot;

/* Collect map entry pointers into a pre-walk snapshot so a callback that
 * triggers a guard reset cannot invalidate the iteration. Retired strings
 * stay valid until destroy. */
static bool config_ini_snapshot_collect(const void *key_slot,
										const void *value_slot, void *context)
{
	ConfigIniSnapshot *snapshot = (ConfigIniSnapshot *)context;
	const char *key_str = *(const char *const *)key_slot;
	const char *value_str = *(const char *const *)value_slot;

	/* Defensive: the INI parser never stores NULL slots, but skip rather
	 * than dereference if a future source does. */
	if (!key_str || !value_str)
		return true;

	if (snapshot->count < snapshot->capacity) {
		snapshot->pairs[snapshot->count].key = key_str;
		snapshot->pairs[snapshot->count].value = value_str;
		snapshot->count++;
	}
	return true;
}

size_tResult fun_config_for_each_ini(Config *config, FunConfigIniEachFn each,
									 void *context)
{
	size_tResult result;
	result.value = 0;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !each) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	if (!config->ini_map_valid)
		return result;

	/* Defense in depth: the public Config can be forged, and the bridge
	 * reinterprets slots as char *. Refuse anything that is not the
	 * string→string map built by config_create_map(). */
	if (config->ini_map.key_size != sizeof(char *) ||
		config->ini_map.value_size != sizeof(char *)) {
		result.error = fun_error_result(ERROR_CODE_CONFIG_PARSE_ERROR,
										"INI map has an unexpected layout");
		return result;
	}

	ErrorResult drain_err = config_ini_drain(config);
	if (fun_error_is_error(drain_err)) {
		result.error = drain_err;
		return result;
	}

	ConfigIniSnapshot snapshot = { 0 };
	snapshot.capacity = fun_hashmap_size(&config->ini_map);
#ifdef FUN_INI_TEST_SEAMS
	if (g_ini_seam_snapshot_overflow > 0) {
		g_ini_seam_snapshot_overflow--;
		snapshot.capacity = SIZE_MAX / sizeof(ConfigIniSnapshotPair) + 1;
	}
#endif
	if (snapshot.capacity > SIZE_MAX / sizeof(ConfigIniSnapshotPair)) {
		result.error = ERROR_RESULT_MEMORY_ALLOCATION_FAILED;
		return result;
	}
	if (snapshot.capacity > 0) {
#ifdef FUN_INI_TEST_SEAMS
		if (g_ini_seam_snapshot_alloc_fail > 0) {
			g_ini_seam_snapshot_alloc_fail--;
			result.error = g_ini_seam_snapshot_alloc_error;
			return result;
		}
#endif
		MemoryResult snapshot_mem = fun_memory_allocate(
			snapshot.capacity * sizeof(ConfigIniSnapshotPair));
		if (fun_error_is_error(snapshot_mem.error)) {
			result.error = snapshot_mem.error;
			return result;
		}
		snapshot.pairs = (ConfigIniSnapshotPair *)snapshot_mem.value;
		(void)fun_hashmap_for_each(&config->ini_map,
								   config_ini_snapshot_collect, &snapshot);
	}

	ConfigIniWalk walk = { each, context, 0 };
	for (size_t i = 0; i < snapshot.count; i++) {
		walk.visited++;
		if (!walk.each(snapshot.pairs[i].key, snapshot.pairs[i].value,
					   walk.context))
			break;
	}
	config_free_buffer((char *)snapshot.pairs);

	result.value = walk.visited;
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_destroy (tasks 26, 2.13, 81-86)
 * ------------------------------------------------------------------ */

/* Free the exact-sized per-entry string copies owned by a string map. */
static bool config_string_entry_free(const void *key_slot,
									 const void *value_slot, void *context)
{
	(void)context;
	char *key = *(char *const *)key_slot;
	char *value = *(char *const *)value_slot;
	if (key) {
		Memory mem = key;
		(void)fun_memory_free(&mem);
	}
	if (value) {
		Memory mem = value;
		(void)fun_memory_free(&mem);
	}
	return true;
}

static bool config_map_has_string_layout(const HashMap *map)
{
	return map->key_size == sizeof(char *) && map->value_size == sizeof(char *);
}

voidResult fun_config_destroy(Config *config)
{
	voidResult result;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config)
		return result;

	if (config == &g_config)
		g_config_initialized = false;

	ErrorResult close_error = ERROR_RESULT_NO_ERROR;
	ConfigIniStream *s = config->ini_stream;
	bool keep_stream = false;
	if (s) {
		if (s->handle_open) {
			close_error = config_ini_close_stream(s);
			if (fun_error_is_error(close_error) && s->handle_open)
				keep_stream = true;
		}
		config_ini_free_retired(s);
		if (!keep_stream) {
			config_ini_free_stream(s);
			config->ini_stream = NULL;
		}
	}

	/* Destroy hashmaps (free owned string copies, then bucket allocations) */
	if (config->cli_map_valid) {
		if (config_map_has_string_layout(&config->cli_map))
			(void)fun_hashmap_for_each(&config->cli_map,
									   config_string_entry_free, NULL);
		fun_hashmap_destroy(&config->cli_map);
		config->cli_map_valid = false;
	}
	if (config->ini_map_valid) {
		if (config_map_has_string_layout(&config->ini_map))
			(void)fun_hashmap_for_each(&config->ini_map,
									   config_string_entry_free, NULL);
		fun_hashmap_destroy(&config->ini_map);
		config->ini_map_valid = false;
	}
	if (config->env_map_valid) {
		if (config_map_has_string_layout(&config->env_map))
			(void)fun_hashmap_for_each(&config->env_map,
									   config_string_entry_free, NULL);
		fun_hashmap_destroy(&config->env_map);
		config->env_map_valid = false;
	}

	/* A destroyed Config must not retain a writable file path */
	config->ini_path_valid = false;
	config->ini_path_buf[0] = '\0';

	if (fun_error_is_error(close_error))
		result.error = close_error;
	return result;
}
