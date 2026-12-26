#ifndef LIBRARY_CONFIG_H
#define LIBRARY_CONFIG_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "../async/async.h"
#include "../error/error.h"
#include "../hashmap/hashmap.h"
#include "../memory/memory.h"
#include "../string/string.h"

/*
 * Config Module
 *
 * Provides cascading configuration management for CLI applications built
 * without stdlib dependencies. Sources are checked in priority order:
 *
 *   1. Command-line: --config:key=value  (highest priority)
 *   2. Environment:  APPNAME_KEY (dots become underscores, uppercase)
 *   3. INI file:     {exe_dir}/{app_name}.ini (lowest priority)
 *
 * CLI format:  --config:database.host=localhost
 *              --config:server.port=5432
 * Env format:  MYAPP_DATABASE_HOST=localhost  (for app_name "myapp")
 *              MYAPP_SERVER_PORT=5432
 * INI format:  database.host = localhost
 *              ; lines starting with ; or # are comments
 *              server.port = 5432
 *
 * Usage example:
 *   Config cfg = { 0 };
 *   AsyncResult init = fun_config_init(&cfg, "myapp", argc, argv);
 *   if (fun_error_is_error(fun_async_await_result(init, -1))) { return 1; }
 *
 *   StringResult host = fun_config_get_string(&cfg, "database.host");
 *   if (fun_error_is_ok(host.error)) { use(host.value); }
 *
 *   int64_t port = fun_config_get_int_or_default(&cfg, "server.port", 8080).value;
 *
 *   fun_config_destroy(&cfg);
 *
 * Boolean values: "true"/"false", "1"/"0", "yes"/"no" (case-insensitive)
 * Integer values: decimal integers, negative integers supported
 * All keys are case-sensitive.
 */

/* Buffer size limits */
#define CONFIG_APP_NAME_MAX 256
/* Per-entry INI bounds; an overlong key or value ignores the whole line. */
#define CONFIG_INI_KEY_MAX 256
#define CONFIG_INI_VALUE_MAX 2048
/* Per-line carry buffer: key + value + '=' + CRLF + 64 bytes slack. */
#define CONFIG_INI_LINE_MAX \
	(CONFIG_INI_KEY_MAX + CONFIG_INI_VALUE_MAX + 1 + 2 + 64)
/* Total parsed INI bytes bound (2 MiB). */
#define CONFIG_INI_MAX_BYTES (2u * 1024u * 1024u)
/*
 * Portable INI path limits applied on every platform:
 * - CONFIG_INI_FILENAME_MAX (255): the "{app_name}.ini" filename component
 *   may not exceed 255 bytes.
 * - CONFIG_INI_PATH_MAX (260): the raw concatenated full path
 *   strlen(exe_dir) + separator (0 when exe_dir ends in '/' or '\', else 1)
 *   + strlen(app_name) + 4 may not reach 260 bytes.
 * The raw length is computed from the raw executable-directory string before
 * Path parsing/rendering/normalization; it is explicitly NOT derived from the
 * rendered Path string (Windows Path rendering can strip drive/UNC prefixes).
 * When either limit is exceeded (or exe_dir is empty or the app name is not a
 * single component), INI loading and path capture are skipped: initialization
 * succeeds with ini_path_valid false and an empty ini_path_buf, INI is treated
 * as absent, and fun_config_set_ini() returns ERROR_CODE_CONFIG_INI_NOT_FOUND.
 */
#define CONFIG_INI_FILENAME_MAX 255
#define CONFIG_INI_PATH_MAX 260
/* fun_config_set_ini() rewrite cap (64 KiB); larger files/results report
 * ERROR_CODE_CONFIG_INI_WRITE_TOO_LARGE. */
#define CONFIG_INI_BUFFER_SIZE 65536
#define CONFIG_PATH_MAX 512

/*
 * Config struct - OPAQUE. Always use the API functions.
 *
 * Its layout changed when the fixed CLI/environment pools were removed: every
 * CLI, environment and INI entry is now an owned per-entry heap copy freed by
 * fun_config_destroy(). Callers that were compiled against an older header
 * must be recompiled. Do not copy this struct; pass pointers to all API
 * functions. Call fun_config_destroy() when done to release all memory.
 */
typedef struct {
	char app_name_buf[CONFIG_APP_NAME_MAX]; /* Owned copy of app name */
	char ini_path_buf[CONFIG_PATH_MAX]; /* Owned copy of resolved INI path */
	HashMap cli_map; /* CLI args key→value (owned per-entry copies) */
	HashMap ini_map; /* INI file key→value (owned per-entry copies) */
	HashMap env_map; /* Env var cache key→value (owned per-entry copies) */
	bool cli_map_valid;
	bool ini_map_valid;
	bool env_map_valid;
	bool ini_path_valid; /* ini_path_buf was captured at init */
} Config;

/* Result type for String values */
#ifndef STRING_RESULT_DEFINED
#define STRING_RESULT_DEFINED
DEFINE_RESULT_TYPE(String);
#endif

/*
 * Initialise a caller-owned Config from CLI, environment and INI sources.
 *
 * The Config is zero-initialised on entry and any partial state is released on
 * failure. The caller owns the Config and releases it with
 * fun_config_destroy(). Sources cascade CLI -> environment -> INI.
 *
 * Application identity:
 * - A non-NULL, non-empty app_name shorter than CONFIG_APP_NAME_MAX is used
 *   directly. An empty app_name or one with length >= CONFIG_APP_NAME_MAX is
 *   ERROR_CODE_CONFIG_INVALID_APP_NAME (never truncated).
 * - A NULL app_name triggers identity resolution: FUNDAMENTAL_APP_NAME wins
 *   (read in full, length >= CONFIG_APP_NAME_MAX rejected with
 *   ERROR_CODE_CONFIG_INVALID_APP_NAME; an empty value falls through to argv),
 *   else basename(argv[0]) with any directory and a trailing ".exe" stripped
 *   (length judged after stripping; stripped length >= CONFIG_APP_NAME_MAX is
 *   rejected, never truncated), else no identity. The basename step is skipped
 *   without dereferencing argv when argv is NULL, argc is 0, or argv[0] is NULL
 *   or empty. With no identity no INI file is loaded and no environment prefix
 *   is used; only --config: command-line values are read.
 *
 * The environment prefix is the app name uppercased with every character not
 * in [A-Za-z0-9] replaced by '_' (e.g. "fundamental-cli" -> FUNDAMENTAL_CLI_);
 * keys keep the dot-to-underscore uppercase transform. The transformed name is
 * built at full length (no 512-byte truncation); an allocation failure
 * propagates without looking up a partial name.
 *
 * CLI and environment values are stored as per-entry exact-size heap copies
 * owned by the Config and released by fun_config_destroy(); they are lossless
 * up to platform environment limits regardless of how many or how large other
 * values are. Environment lookup sizes the value and retries when needed, so
 * values are never truncated at 1024 bytes; the Linux /proc/self/environ
 * fallback streams the whole block with no 64 KiB cap. Lookup errors surface as
 * ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED; allocation errors propagate unchanged.
 *
 * The INI file is located at {exe_dir}/{app_name}.ini and is read eagerly and
 * without a 64 KiB cap through the file-handle/stream APIs (no stat/lseek size
 * probe), up to CONFIG_INI_MAX_BYTES total payload bytes. Entry bounds are
 * CONFIG_INI_KEY_MAX and CONFIG_INI_VALUE_MAX; a key or value longer than its
 * bound makes the whole line ignored, and a line longer than
 * CONFIG_INI_LINE_MAX is ignored and the lexer resynchronises at the next line
 * ending. Duplicate keys silently keep the first value. A missing INI file, a
 * link or a non-regular INI path is treated as absent and yields zero INI pairs;
 * an open/read failure (for example permission denial or a refused platform I/O
 * ring) is reported as an initialisation failure.
 *
 * Portable INI path limits apply on every platform: if the {app_name}.ini
 * filename component exceeds CONFIG_INI_FILENAME_MAX (255) bytes or the raw
 * concatenated path length (strlen(exe_dir) + one separator unless exe_dir
 * ends in '/' or '\' + strlen(app_name) + 4), computed before Path
 * parsing/rendering/normalization from the raw executable-directory string
 * rather than from any rendered Path, reaches CONFIG_INI_PATH_MAX (260) bytes,
 * or exe_dir is empty or the app name is not a single component, INI loading
 * and path capture are skipped: initialization succeeds with ini_path_valid
 * false and an empty ini_path_buf, INI is treated as absent, and
 * fun_config_set_ini() returns ERROR_CODE_CONFIG_INI_NOT_FOUND. Initialization
 * does not return PATH_TOO_LONG or FILE_IO_FAILED for this case. The full app
 * name is still used for environment-prefix lookups.
 *
 * @param config    Caller-owned Config to initialise (must not be NULL).
 * @param app_name  Application name, or NULL to resolve identity (see above).
 * @param argc      Argument count (pass 0 to skip CLI parsing).
 * @param argv      Argument vector (pass NULL to skip CLI parsing).
 *
 * @return AsyncResult reporting completion through its terminal status.
 *         Error codes: ERROR_CODE_NULL_POINTER (NULL config),
 *                      ERROR_CODE_CONFIG_INVALID_APP_NAME (empty or overlong
 *                      app_name / FUNDAMENTAL_APP_NAME / argv basename),
 *                      ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED (environment
 *                      identity lookup failure),
 *                      CLI parser errors (allocation, hash-map errors),
 *                      file/stream errors on INI open/read failure,
 *                      memory allocation errors.
 */
AsyncResult fun_config_init(Config *config, String app_name, int argc,
							const char **argv);

/*
 * Get string value by key using cascade: CLI → env → INI.
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Configuration key in dotted notation (e.g., "database.host").
 *
 * @return StringResult.value contains the string on success (NULL on error).
 *         Error codes: ERROR_CODE_CONFIG_KEY_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED,
 *                      memory allocation and hash-map errors,
 *                      ERROR_CODE_NULL_POINTER
 */
CanReturnError(String) fun_config_get_string(Config *config, String key);

/*
 * Get integer value by key using cascade: CLI → env → INI.
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Configuration key.
 *
 * @return int64_tResult.value contains the integer on success (0 on error).
 *         Error codes: ERROR_CODE_CONFIG_KEY_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_PARSE_ERROR,
 *                      ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED,
 *                      memory allocation and hash-map errors,
 *                      ERROR_CODE_NULL_POINTER
 */
CanReturnError(int64_t) fun_config_get_int(Config *config, String key);

/*
 * Get boolean value by key using cascade: CLI → env → INI.
 *
 * Accepted true values:  "true", "1", "yes" (case-insensitive)
 * Accepted false values: "false", "0", "no" (case-insensitive)
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Configuration key.
 *
 * @return boolResult.value contains the boolean on success (false on error).
 *         Error codes: ERROR_CODE_CONFIG_KEY_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_PARSE_ERROR,
 *                      ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED,
 *                      memory allocation and hash-map errors,
 *                      ERROR_CODE_NULL_POINTER
 */
CanReturnError(bool) fun_config_get_bool(Config *config, String key);

/*
 * Get string value or default if key not found.
 * Never returns a KEY_NOT_FOUND error: the default is substituted only when
 * the lookup reports KEY_NOT_FOUND. Every other error (environment lookup,
 * allocation, hash-map, NULL pointer) is returned unchanged and the default is
 * ignored.
 *
 * @param config         Pointer to Config.
 * @param key            Configuration key.
 * @param default_value  Returned when key is absent.
 */
StringResult fun_config_get_string_or_default(Config *config, String key,
											  String default_value);

/*
 * Get integer value or default if key not found.
 * Never returns a KEY_NOT_FOUND error: the default is substituted only when
 * the lookup reports KEY_NOT_FOUND. Parse errors, environment lookup errors,
 * allocation/hash-map errors and NULL pointer errors are returned with the
 * default ignored.
 *
 * @param config         Pointer to Config.
 * @param key            Configuration key.
 * @param default_value  Returned when key is absent.
 */
int64_tResult fun_config_get_int_or_default(Config *config, String key,
											int64_t default_value);

/*
 * Get boolean value or default if key not found.
 * Never returns a KEY_NOT_FOUND error: the default is substituted only when
 * the lookup reports KEY_NOT_FOUND. Parse errors, environment lookup errors,
 * allocation/hash-map errors and NULL pointer errors are returned with the
 * default ignored.
 *
 * @param config         Pointer to Config.
 * @param key            Configuration key.
 * @param default_value  Returned when key is absent.
 */
boolResult fun_config_get_bool_or_default(Config *config, String key,
										  bool default_value);

/*
 * Check if a key exists in any source without retrieving its value.
 *
 * @param config  Pointer to Config.
 * @param key     Configuration key to check.
 *
 * @return boolResult.value = true if key found, false if not or on error.
 *         No KEY_NOT_FOUND error is returned (missing key -> false with no
 *         error). Every other lookup error (for example
 *         ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED, allocation or hash-map errors)
 *         is returned with value false and is not hidden.
 */
boolResult fun_config_has(Config *config, String key);

/*
 * Persist one key/value pair to the INI file this Config was loaded from.
 *
 * Updates the last line whose key matches exactly, or appends a new
 * "key = value" line when no line matches. Matching is by exact key after
 * trimming, so "fundamental" does not match "fundamental_extra". The last
 * matching occurrence is the one rewritten; the reader keeps the first
 * duplicate value, so a value written to a duplicated key may not read back
 * until the earlier duplicate is removed.
 *
 * Only the value token changes. Leading indentation, spacing around '=', a
 * trailing empty value span, trailing spaces and tabs, whole-line comments,
 * duplicate earlier lines, unrelated lines and every line ending are preserved.
 * A value that already reads back identically is not written at all.
 *
 * Values are written verbatim, except that a value whose first and last
 * characters are both '"' is wrapped in one extra quote pair so it round-trips
 * through the parser's quote stripping. Values the dialect cannot represent are
 * rejected: a leading or trailing space or tab, or any CR/LF. Keys are rejected
 * when empty, all whitespace, padded with a space or tab, containing '=' or
 * CR/LF, or beginning with ';' or '#'.
 *
 * The INI file is never created. A file that is missing now, was missing at
 * init, was deleted after init, or was deleted before the write fails with
 * ERROR_CODE_CONFIG_INI_NOT_FOUND, as does a path that is a symbolic link or
 * other reparse point, so a file swapped for a link after load is never written
 * through. The same ERROR_CODE_CONFIG_INI_NOT_FOUND is returned when
 * fun_config_init() skipped INI path capture under the portable
 * CONFIG_INI_FILENAME_MAX / CONFIG_INI_PATH_MAX limits (see fun_config_init()).
 * A non-regular target (directory, FIFO, device) or any other
 * open/read/write failure reports ERROR_CODE_CONFIG_INI_WRITE_FAILED and can
 * never block the call. fun_config_init() treats a link or non-regular INI
 * path as absent on read. App names containing '/', '\' or ':' are not used as
 * an INI read or write target: no INI is loaded and the write reports
 * ERROR_CODE_CONFIG_INI_NOT_FOUND. A file or rewritten result larger than
 * CONFIG_INI_BUFFER_SIZE (64 KiB) fails with
 * ERROR_CODE_CONFIG_INI_WRITE_TOO_LARGE (distinct from
 * ERROR_CODE_BUFFER_TOO_SMALL) and is left untouched. Any failure detected
 * before the write leaves the file byte-identical; a failure during the write
 * can leave it partially written (no atomic replacement; the file is truncated
 * on the write open, so a failure there can leave it empty). The write does
 * not fsync.
 *
 * CLI and environment lookups are lossless up to platform environment limits:
 * there is no fixed 1024-byte environment lookup buffer and no 64 KiB Linux
 * /proc/self/environ fallback cap, and values are returned complete. INI entry
 * bounds are documented on fun_config_init().
 *
 * This does not refresh the Config: accessors keep returning the values read by
 * fun_config_init() until the caller initialises the configuration again.
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Key to persist (must not be NULL).
 * @param value   Value to write (must not be NULL; the empty string is valid).
 *
 * @return boolResult.value = true when an existing line was updated (including
 *         an already-equal value), false when a line was appended.
 *         Error codes: ERROR_CODE_NULL_POINTER,
 *                      ERROR_CODE_CONFIG_PARSE_ERROR,
 *                      ERROR_CODE_CONFIG_INI_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_INI_WRITE_TOO_LARGE,
 *                      ERROR_CODE_CONFIG_INI_WRITE_FAILED,
 *                      memory allocation errors
 */
boolResult fun_config_set_ini(Config *config, String key, String value);

/*
 * Visitor callback for fun_config_for_each_ini().
 *
 * key and value point into the Config's owned INI storage; they must not be
 * freed or modified by the caller. They remain valid until
 * fun_config_destroy() is called. Copy them if they must outlive the Config.
 *
 * Return true to continue iteration, false to stop early. Stopping early is
 * not an error.
 */
typedef bool (*FunConfigIniEachFn)(String key, String value, void *context);

/*
 * Visit every key/value pair loaded from the INI file.
 *
 * Only INI entries are visited; values supplied through the command line
 * (--config:key=value) or environment (APPNAME_KEY) are excluded. Lines the
 * INI parser ignores (blank lines, comments, malformed lines) are absent.
 * Iteration order is unspecified. The Config must not be modified or destroyed
 * during the walk; calling fun_config_destroy() from the callback frees the
 * storage being walked.
 *
 * Keys and values are owned by the Config and remain valid until
 * fun_config_destroy(); copy them if they must outlive the Config.
 *
 * @param config   Pointer to Config (must not be NULL).
 * @param each     Callback invoked once per pair (must not be NULL).
 * @param context  Caller pointer passed unchanged to each callback (may be NULL).
 *
 * @return size_tResult.value = number of pairs visited, including the pair on
 *         which the callback returned false.
 *         Error codes: ERROR_CODE_NULL_POINTER
 */
CanReturnError(size_t)
	fun_config_for_each_ini(Config *config, FunConfigIniEachFn each,
							void *context);

/*
 * Free all resources held by the Config.
 *
 * After calling this, the Config is invalid. Passing NULL is a no-op.
 *
 * @param config  Pointer to Config to destroy.
 */
voidResult fun_config_destroy(Config *config);

/*
 * Get the global config instance.
 *
 * Returns a pointer to the global Config initialised by startup Phase 4, or
 * NULL before that initialisation has succeeded. Do not pass the returned
 * pointer to fun_config_destroy() (that frees the global's storage).
 * Read-only access, including fun_config_for_each_ini(), is safe.
 *
 * @return Pointer to the global Config, or NULL before init
 */
Config *fun_config_get_global(void);

#endif /* LIBRARY_CONFIG_H */
