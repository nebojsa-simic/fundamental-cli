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
#include "configPlatformEnv.h"
#include "iniParser.h"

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

/* ------------------------------------------------------------------
 * Cascade lookup: CLI → env → INI
 * Returns the lookup error and stores an owned value pointer in *out_value.
 * For env hits, copies key and value into env_map (owned exact-size copies).
 * ------------------------------------------------------------------ */
static ErrorResult config_cascade_lookup(Config *config, const char *key,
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

	/* 3. INI map */
	if (config->ini_map_valid) {
		char *val = NULL;
		ErrorResult err = fun_hashmap_get(&config->ini_map, &key, &val);
		if (fun_error_is_ok(err)) {
			*out_value = val;
			return ERROR_RESULT_NO_ERROR;
		}
		if (err.code == ERROR_CODE_KEY_NOT_FOUND)
			return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;
		return err;
	}

	return ERROR_RESULT_CONFIG_KEY_NOT_FOUND;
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

static ErrorResult config_store_ini_pair(Config *cfg, const char *key,
										 const char *value)
{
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

/*
 * Read the INI file eagerly through the handle/stream APIs and feed it to the
 * incremental lexer. Returns an error on open/read/close failure; a missing or
 * absent (link/non-regular) INI path yields no pairs and no error.
 */
static ErrorResult config_load_ini_file(Config *cfg, const char *ini_path)
{
	FileHandle handle = { 0 };
	ErrorResult open_err = fun_async_await_result(
		fun_file_open(&handle, ini_path, FUN_FILE_READ, FILE_MODE_AUTO), -1);
	if (fun_error_is_error(open_err)) {
		if (open_err.code == ERROR_CODE_FILE_NOT_FOUND ||
			open_err.code == ERROR_CODE_PATH_INVALID ||
			open_err.code == ERROR_CODE_FILE_NOT_REGULAR)
			return ERROR_RESULT_NO_ERROR;
		return open_err;
	}

	FunFileStreamState file_state;
	FunStream stream;
	ErrorResult stream_err = fun_async_await_result(
		fun_stream_from_file(&file_state, &handle, &stream), -1);
	if (fun_error_is_error(stream_err)) {
		(void)fun_async_await_result(fun_file_close(&handle), -1);
		return stream_err;
	}

	IniLexer lexer;
	fun_ini_lexer_init(&lexer);

	char chunk[4096];
	size_t total = 0;
	ErrorResult failure = ERROR_RESULT_NO_ERROR;

	for (;;) {
		size_t got = 0;
		ErrorResult read_err = fun_async_await_result(
			fun_stream_read(&stream, chunk, sizeof(chunk), &got), -1);
		if (fun_error_is_error(read_err)) {
			failure = read_err;
			break;
		}
		if (got == 0)
			break;

		size_t remaining = CONFIG_INI_MAX_BYTES - total;
		size_t take = got < remaining ? got : remaining;
		total += take;

		fun_ini_lexer_begin_chunk(&lexer, chunk, take);
		const char *key = NULL;
		const char *value = NULL;
		while (ini_lexer_next(&lexer, &key, &value)) {
			ErrorResult store_err = config_store_ini_pair(cfg, key, value);
			if (fun_error_is_error(store_err)) {
				failure = store_err;
				break;
			}
		}
		if (fun_error_is_error(failure))
			break;
		if (take < got || total >= CONFIG_INI_MAX_BYTES)
			break;
	}

	if (fun_error_is_ok(failure)) {
		fun_ini_lexer_finish(&lexer);
		const char *key = NULL;
		const char *value = NULL;
		while (ini_lexer_next(&lexer, &key, &value)) {
			ErrorResult store_err = config_store_ini_pair(cfg, key, value);
			if (fun_error_is_error(store_err)) {
				failure = store_err;
				break;
			}
		}
	}

	ErrorResult close_err = fun_async_await_result(fun_file_close(&handle), -1);
	if (fun_error_is_ok(failure) && fun_error_is_error(close_err))
		failure = close_err;
	return failure;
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
									  FUN_PATH_MAX_COMPONENTS };
				ErrorResult exe_dir_err = fun_path_from_cstr(
					exe_dir, exe_dir_buf, sizeof(exe_dir_buf), &exe_dir_path);

				/* Join exe_dir + ini_filename -> full ini Path */
				const char *ini_comp[] = { ini_filename };
				Path ini_file_path = { ini_comp, 1, false, 1 };
				const char *joined_comps[FUN_PATH_MAX_COMPONENTS + 1];
				_Static_assert(
					sizeof(joined_comps) / sizeof(joined_comps[0]) ==
						FUN_PATH_MAX_COMPONENTS + 1,
					"joined_comps must match FUN_PATH_MAX_COMPONENTS + 1");
				Path joined_path = { joined_comps, 0, false,
									 FUN_PATH_MAX_COMPONENTS + 1 };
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

				if (fun_error_is_ok(path_err)) {
					error = config_load_ini_file(cfg, ini_path);
					if (fun_error_is_error(error))
						goto fail;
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
	ErrorResult err = config_cascade_lookup(config, key, &val);
	if (fun_error_is_ok(err)) {
		result.value = true;
		return result;
	}
	if (err.code != ERROR_CODE_CONFIG_KEY_NOT_FOUND)
		result.error = err;
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_set_ini
 * ------------------------------------------------------------------ */

static bool cfg_is_blank(char c)
{
	/* Keep in sync with set_is_blank() in iniParser.c */
	return c == ' ' || c == '\t';
}

/* Can the dialect represent this key on a line it would parse back? */
static bool cfg_key_is_writable(const char *key)
{
	size_t len = cfg_strlen(key);
	if (len == 0 || cfg_is_blank(key[0]) || cfg_is_blank(key[len - 1]))
		return false;

	/* A key starting with a comment marker would be read as a comment */
	if (key[0] == ';' || key[0] == '#')
		return false;

	for (size_t i = 0; i < len; i++) {
		char c = key[i];
		if (c == '=' || c == '\r' || c == '\n')
			return false;
	}
	return true;
}

/* The reader trims surrounding blanks, so they cannot round-trip */
static bool cfg_value_is_writable(const char *value)
{
	size_t len = cfg_strlen(value);
	if (len > 0 && (cfg_is_blank(value[0]) || cfg_is_blank(value[len - 1])))
		return false;

	for (size_t i = 0; i < len; i++) {
		if (value[i] == '\r' || value[i] == '\n')
			return false;
	}
	return true;
}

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

boolResult fun_config_set_ini(Config *config, String key, String value)
{
	boolResult result;
	result.value = false;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !key || !value) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	if (!cfg_key_is_writable(key) || !cfg_value_is_writable(value)) {
		result.error = ERROR_RESULT_CONFIG_PARSE_ERROR;
		return result;
	}

	/* Never guess a path: a Config loaded without one has no file to write */
	if (!config->ini_path_valid) {
		result.error = ERROR_RESULT_CONFIG_INI_NOT_FOUND;
		return result;
	}

	MemoryResult buffer_alloc = fun_memory_allocate(CONFIG_INI_BUFFER_SIZE + 1);
	if (fun_error_is_error(buffer_alloc.error)) {
		result.error = buffer_alloc.error;
		return result;
	}
	Memory buffer = buffer_alloc.value;

	FileHandle read_handle = { 0 };
	ErrorResult open_err =
		fun_async_await_result(fun_file_open(&read_handle, config->ini_path_buf,
											 FUN_FILE_READ, FILE_MODE_AUTO),
							   -1);
	if (fun_error_is_error(open_err)) {
		result.error = (open_err.code == ERROR_CODE_FILE_NOT_FOUND ||
						open_err.code == ERROR_CODE_PATH_INVALID) ?
						   ERROR_RESULT_CONFIG_INI_NOT_FOUND :
						   ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
		fun_memory_free(&buffer);
		return result;
	}

	size_t bytes_read = 0;
	ErrorResult read_err = fun_async_await_result(
		fun_file_read_whole(&read_handle, buffer, &bytes_read), -1);
	ErrorResult close_read =
		fun_async_await_result(fun_file_close(&read_handle), -1);
	if (fun_error_is_ok(read_err) && fun_error_is_error(close_read))
		read_err = close_read;

	if (fun_error_is_error(read_err)) {
		if (read_err.code == ERROR_CODE_BUFFER_TOO_SMALL)
			result.error = ERROR_RESULT_CONFIG_INI_WRITE_TOO_LARGE;
		else if (read_err.code == ERROR_CODE_FILE_NOT_FOUND ||
				 read_err.code == ERROR_CODE_PATH_INVALID)
			result.error = ERROR_RESULT_CONFIG_INI_NOT_FOUND;
		else
			result.error = ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
		fun_memory_free(&buffer);
		return result;
	}
	if (bytes_read > CONFIG_INI_BUFFER_SIZE) {
		result.error = ERROR_RESULT_CONFIG_INI_WRITE_TOO_LARGE;
		fun_memory_free(&buffer);
		return result;
	}

	size_t out_len = 0;
	bool changed = false;
	bool updated = false;
	ErrorResult set_err = fun_ini_set_line((char *)buffer, bytes_read,
										   CONFIG_INI_BUFFER_SIZE, key, value,
										   &out_len, &changed, &updated);
	if (fun_error_is_error(set_err)) {
		result.error = set_err.code == ERROR_CODE_BUFFER_TOO_SMALL ?
						   ERROR_RESULT_CONFIG_INI_WRITE_TOO_LARGE :
						   set_err;
		fun_memory_free(&buffer);
		return result;
	}
	if (!changed) {
		result.value = updated;
		fun_memory_free(&buffer);
		return result;
	}

	FileHandle write_handle = { 0 };
	ErrorResult wopen_err = fun_async_await_result(
		fun_file_open(&write_handle, config->ini_path_buf,
					  (FunFileFlags)(FUN_FILE_WRITE |
									 FUN_FILE_REQUIRE_EXISTING |
									 FUN_FILE_TRUNCATE),
					  FILE_MODE_AUTO),
		-1);
	if (fun_error_is_error(wopen_err)) {
		result.error = (wopen_err.code == ERROR_CODE_FILE_NOT_FOUND ||
						wopen_err.code == ERROR_CODE_PATH_INVALID) ?
						   ERROR_RESULT_CONFIG_INI_NOT_FOUND :
						   ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
		fun_memory_free(&buffer);
		return result;
	}

	ErrorResult write_err = fun_async_await_result(
		fun_file_write_at(&write_handle, 0, buffer, out_len), -1);
	ErrorResult close_write =
		fun_async_await_result(fun_file_close(&write_handle), -1);
	if (fun_error_is_ok(write_err) && fun_error_is_error(close_write))
		write_err = close_write;

	if (fun_error_is_error(write_err)) {
		if (write_err.code == ERROR_CODE_FILE_NOT_FOUND ||
			write_err.code == ERROR_CODE_PATH_INVALID)
			result.error = ERROR_RESULT_CONFIG_INI_NOT_FOUND;
		else
			result.error = ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
	} else {
		result.value = updated;
	}

	fun_memory_free(&buffer);
	return result;
}

/* ------------------------------------------------------------------
 * fun_config_for_each_ini
 * ------------------------------------------------------------------ */

typedef struct {
	FunConfigIniEachFn each;
	void *context;
	size_t visited;
} ConfigIniWalk;

/* Bridge hashmap entries (char* key/value slots) to the public callback */
static bool config_ini_walk_bridge(const void *key, const void *value,
								   void *context)
{
	ConfigIniWalk *walk = (ConfigIniWalk *)context;
	const char *key_str = *(const char *const *)key;
	const char *value_str = *(const char *const *)value;

	/* Defensive: the INI parser never stores NULL slots, but skip rather
	 * than dereference if a future source does. */
	if (!key_str || !value_str)
		return true;

	walk->visited++;
	return walk->each(key_str, value_str, walk->context);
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

	ConfigIniWalk walk = { each, context, 0 };
	ErrorResult walk_error =
		fun_hashmap_for_each(&config->ini_map, config_ini_walk_bridge, &walk);

	result.value = walk.visited;
	result.error = walk_error;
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

	return result;
}
