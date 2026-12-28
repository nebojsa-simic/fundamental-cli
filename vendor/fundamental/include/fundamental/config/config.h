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
#define CONFIG_PATH_MAX 512

/* Opaque lazy INI stream state owned by Config (defined in config.c). */
struct ConfigIniStream;

/*
 * Config struct - OPAQUE. Always use the API functions.
 *
 * Its layout changed when the fixed CLI/environment pools were removed: every
 * CLI, environment and INI entry is now an owned per-entry heap copy freed by
 * fun_config_destroy(), and lazy INI loading adds one opaque pointer field.
 * Callers that were compiled against an older header must be recompiled. Do
 * not copy this struct; pass pointers to all API functions. Call
 * fun_config_destroy() when done to release all memory.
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
	struct ConfigIniStream *ini_stream; /* Opaque lazy INI stream state */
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
 * The INI file is located at {exe_dir}/{app_name}.ini and is loaded lazily.
 * fun_config_init() only captures and validates the path; it does not open or
 * read the INI file and reports no INI open/read failure. The first
 * INI-consulting accessor (a lookup or enumeration that reaches the INI source
 * and does not hit the cache) lazily allocates stream state, opens the current
 * path and pumps the incremental lexer through the file-handle/stream APIs (no
 * stat/lseek size probe), up to CONFIG_INI_MAX_BYTES total payload bytes.
 * Command-line and environment hits never open or touch the INI source. Getter
 * lookups stop pumping as soon as the requested key is stored, at EOF, at
 * absence or at the byte cap; fun_config_has() and fun_config_for_each_ini()
 * drain any INI-consulted stream to complete, including has() on a cached key.
 * Entry bounds are CONFIG_INI_KEY_MAX and CONFIG_INI_VALUE_MAX; a key or value
 * longer than its bound makes the whole line ignored, and a line longer than
 * CONFIG_INI_LINE_MAX is ignored and the lexer resynchronises at the next line
 * ending. Duplicate keys silently keep the first value. A missing INI file, a
 * link or a non-regular INI path is treated as absent and yields zero INI pairs.
 *
 * Lazy failures are reported by the accessor that encounters them and become
 * sticky until re-initialisation (destroy-then-init on the same Config, or a
 * fresh Config), an in-place modification reset, or a successful
 * fun_config_set_ini(). This includes INI open/read errors (for example
 * permission denial or a refused platform I/O ring), stream I/O errors,
 * change-stamp query failures, parse failures and INI entry-allocation
 * failures. Getter misses and INI-consulted has()/for_each_ini() return the
 * sticky failure; a getter INI cache hit returns its cached value despite a
 * sticky failure unless a guard mismatch reset clears cache and sticky and
 * continues as a miss from byte 0. Lazy stream-state allocation failures and
 * guard-reset allocation failures are not stored sticky and are retried by a
 * later accessor.
 *
 * While the lazy INI handle is open, an internal best-effort change stamp
 * (size, modification time, change time) guards against in-place modification:
 * a mismatch retires the old cache and replays from byte 0 with at most
 * CONFIG_INI_GUARD_MAX_RESTARTS (3) reloads per accessor call. Atomic
 * replacement, rename or delete keeps the open object's old snapshot. Same-size
 * rewrites within filesystem timestamp granularity may go undetected, and a
 * post-write in-place change is undetected while the handle is closed until
 * reopen or re-initialisation. A successful write closes the handle. Old
 * key/value buffers from an in-place reset are retired until
 * fun_config_destroy(), so previously returned key and value pointers stay
 * valid until destroy.
 *
 * Re-initialisation means fun_config_destroy() followed by fun_config_init()
 * on the same Config, or initialising a fresh Config; do not initialise a live
 * Config without destroying it first.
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
 *                      memory allocation errors.
 *         INI open/read failures are NOT reported at initialisation; they are
 *         reported later by the first INI-consulting accessor.
 */
AsyncResult fun_config_init(Config *config, String app_name, int argc,
							const char **argv);

/*
 * Get string value by key using cascade: CLI → env → INI.
 *
 * An INI consultation lazily opens/pumps the INI source. A getter cache hit
 * returns the cached value despite a sticky lazy failure; a getter miss returns
 * any sticky lazy failure, or the failure encountered while pumping (file,
 * stream, stamp, parse or entry-allocation error). A successful in-place guard
 * reset clears the cache/sticky state and continues as a miss.
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Configuration key in dotted notation (e.g., "database.host").
 *
 * @return StringResult.value contains the string on success (NULL on error).
 *         Error codes: ERROR_CODE_CONFIG_KEY_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED,
 *                      lazy INI file/stream/stamp/parse/allocation errors,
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
 *                      lazy INI file/stream/stamp/parse/allocation errors,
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
 *                      lazy INI file/stream/stamp/parse/allocation errors,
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
 * CLI and environment hits short-circuit without touching the INI source.
 * Every call that reaches the INI source, including a cached INI key, runs the
 * lazy stream guard and drains the INI stream to complete (EOF, byte cap or
 * absence) before reporting. A sticky lazy failure or drain failure returns
 * value false with that error.
 *
 * @param config  Pointer to Config.
 * @param key     Configuration key to check.
 *
 * @return boolResult.value = true if key found, false if not or on error.
 *         No KEY_NOT_FOUND error is returned (missing key -> false with no
 *         error). Every other lookup error (for example
 *         ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED, sticky lazy INI failure,
 *         allocation or hash-map errors) is returned with value false and is
 *         not hidden.
 */
boolResult fun_config_has(Config *config, String key);

/*
 * Persist one key/value pair to the INI file this Config was loaded from.
 *
 * Writes are streamed and atomic. The source is scanned and transformed in
 * 4 KiB chunks into an exclusively created temporary file in the target's
 * directory, flushed and atomically substituted for the target. There is no
 * whole-file write cap: files and rewritten results larger than the former
 * 64 KiB limit are supported, and the write path is not bounded by the
 * read/parse CONFIG_INI_MAX_BYTES cap (that cap still bounds the lazy INI
 * accessor pumping/parsing only). No whole INI file is loaded into one memory
 * buffer.
 *
 * Every matching line is updated (so a duplicated key reads back through the
 * reader's first-wins semantics), or a new "key = value" line is appended when
 * no line matches. Matching is by exact key after trimming leading whitespace
 * and key-trailing whitespace, so "fundamental" does not match
 * "fundamental_extra". Write matching uses raw line rules rather than reader
 * entry bounds: lines whose key exceeds CONFIG_INI_KEY_MAX, value exceeds
 * CONFIG_INI_VALUE_MAX or length exceeds CONFIG_INI_LINE_MAX still match and
 * rewrite on a key match. An overlong-key line stays reader-invisible; a
 * value/line shortened within bounds may become readable after rewriting.
 *
 * Only the value token of a differing matching line changes. Leading
 * indentation, spacing around '=', a trailing empty value span, trailing
 * spaces and tabs, whole-line comments, unrelated lines and every line ending
 * (including the dominant EOL choice when appending and bytes after a NUL
 * byte) are preserved. Matching lines whose raw value token already equals the
 * requested value under trim/unquote comparison are copied byte-identical.
 * When every matching line already reads back identically the call succeeds as
 * a no-op without creating a temporary file or needing directory write
 * permission.
 *
 * Values are written verbatim, except that a value whose first and last
 * characters are both '"' is wrapped in one extra quote pair so it round-trips
 * through the parser's quote stripping. Values the dialect cannot represent are
 * rejected: a leading or trailing space or tab, or any CR/LF. Keys are rejected
 * when empty, all whitespace, padded with a space or tab, containing '=' or
 * CR/LF, or beginning with ';' or '#'.
 *
 * The INI file is never created. A file that is missing now, was missing at
 * init, was deleted after init, or disappears before the replacement fails
 * with ERROR_CODE_CONFIG_INI_NOT_FOUND, as does a path that is a symbolic link
 * or other reparse point, so a file swapped for a link is never written
 * through. The same ERROR_CODE_CONFIG_INI_NOT_FOUND is returned when
 * fun_config_init() skipped INI path capture under the portable
 * CONFIG_INI_FILENAME_MAX / CONFIG_INI_PATH_MAX limits (see fun_config_init()).
 * A non-regular target (directory, FIFO, device) or any other
 * open/read/stream/flush/replace failure reports ERROR_CODE_CONFIG_INI_WRITE_FAILED
 * and can never block the call. The lazy INI accessor treats a link or
 * non-regular INI path as absent on read. App names containing '/', '\' or ':'
 * are not used as an INI read or write target: no INI is loaded and the write
 * reports ERROR_CODE_CONFIG_INI_NOT_FOUND.
 *
 * A changed write requires write permission on the target's directory (to
 * create the temporary file) even when the target file itself is writable.
 * The temporary name is deterministic: ".funi-<pid>-<attempt>.tmp" with
 * decimal pid and attempt 0..63. An attempt whose directory prefix plus that
 * attempt's actual basename length reaches CONFIG_INI_PATH_MAX (260) excluding
 * NUL is rejected with ERROR_CODE_CONFIG_INI_WRITE_FAILED before creation on
 * every platform (including Linux, independent of PATH_MAX). Only an
 * exclusive-create collision advances to the next attempt; 64 collisions fail.
 * A pre-existing candidate file or symbolic link is never followed, overwritten
 * or unlinked, and stale temp files from other pids are ignored by config
 * reads.
 *
 * Every failure before replacement leaves the target byte-identical and
 * removes the temporary file on every failure path; a crash may leave a stale
 * temporary file. On Windows replacement uses ReplaceFileW, which preserves
 * target attributes and ACLs (including hidden); directory sync is a no-op.
 * On Linux the temporary file receives the target's full mode bits
 * (st_mode & 07777) and a best-effort fchown to the target's uid/gid before
 * fsync; an unprivileged caller's replacement is owned by the caller while a
 * successful privileged fchown preserves the owner. Extended attributes and
 * POSIX ACLs are not preserved. After rename the target directory is fsynced;
 * EINVAL, ENOTSUP/EOPNOTSUPP and ENOSYS are tolerated as unsupported, while
 * other directory-sync errors report ERROR_CODE_CONFIG_INI_WRITE_FAILED even
 * though the target already holds the complete rewritten file. Retrying the
 * same write after such a failure is a successful no-op and does not sync the
 * directory again.
 *
 * CLI and environment lookups are lossless up to platform environment limits:
 * there is no fixed 1024-byte environment lookup buffer and no 64 KiB Linux
 * /proc/self/environ fallback cap, and values are returned complete. INI entry
 * bounds are documented on fun_config_init().
 *
 * A successful write does not change values already cached: cached INI values
 * stay stale until destroy-and-re-init. It invalidates the lazy INI stream: with
 * no lazy stream yet, the first later lookup reads the post-write file; an
 * open lazy handle is closed first; a complete or absent cache stays complete
 * and keeps its old cached values; an incomplete cache keeps its cached pairs
 * first-wins and reopens the post-write path on the next miss; a sticky lazy
 * error is cleared. Failed writes leave the stream, cache and position
 * untouched. Because a successful write closes the handle, a later external
 * in-place change is undetected until reopen or re-initialisation. If closing
 * the lazy handle fails, the result carries that close error with value false:
 * if the handle remains open (FileHandle.is_open true), invalidation aborts and
 * the close error becomes sticky with stream/handle/cache/position intact so a
 * later successful write retries the close; if the close reset the handle
 * closed, normal invalidation completes and clears sticky, without retrying
 * close on the already-closed handle.
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Key to persist (must not be NULL).
 * @param value   Value to write (must not be NULL; the empty string is valid).
 *
 * @return boolResult.value = true when one or more existing lines matched
 *         (including an all-equal no-op), false when a line was appended.
 *         Error codes: ERROR_CODE_NULL_POINTER,
 *                      ERROR_CODE_CONFIG_PARSE_ERROR,
 *                      ERROR_CODE_CONFIG_INI_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_INI_WRITE_FAILED,
 *                      memory allocation errors
 */
boolResult fun_config_set_ini(Config *config, String key, String value);

/*
 * Remove every line matching key from the INI file this Config was loaded from.
 *
 * Uses the same raw-line matching, key dialect validation, streaming atomic
 * replacement, temporary-file naming, metadata/ACL preservation, error mapping
 * and lazy-stream invalidation as fun_config_set_ini(). Each removed line is
 * deleted together with its line ending; an unterminated final matching line
 * loses only its own bytes. Unmatched bytes (including comments, blank lines,
 * unrelated formatting, mixed CRLF/LF endings and bytes after a NUL byte) are
 * preserved in order.
 *
 * A no-match call succeeds with value false and is a byte-identical no-op
 * without creating a temporary file or needing directory write permission.
 * The INI file is never created. Missing, linked or uncaptured paths report
 * ERROR_CODE_CONFIG_INI_NOT_FOUND; non-regular targets (directory, FIFO) and
 * read/stream/temp/validation/replacement/post-replacement failures report
 * ERROR_CODE_CONFIG_INI_WRITE_FAILED. Failures before replacement leave the
 * target byte-identical and no temporary file. A post-replacement directory
 * sync or source-close failure reports ERROR_CODE_CONFIG_INI_WRITE_FAILED with
 * value false even though the target already holds the complete result.
 *
 * On success (value true or false) the lazy INI stream is invalidated exactly
 * like a successful fun_config_set_ini(): cached values stay stale, an
 * incomplete cache reopens the post-removal file on the next miss, and a
 * sticky error is cleared. Failed removals leave the stream, cache and
 * position untouched; close failures match fun_config_set_ini().
 *
 * @param config  Pointer to Config (must not be NULL).
 * @param key     Key whose lines are removed (must not be NULL).
 *
 * @return boolResult.value = true when at least one line was removed, false
 *         when no line matched or on error.
 *         Error codes: ERROR_CODE_NULL_POINTER,
 *                      ERROR_CODE_CONFIG_PARSE_ERROR,
 *                      ERROR_CODE_CONFIG_INI_NOT_FOUND,
 *                      ERROR_CODE_CONFIG_INI_WRITE_FAILED,
 *                      memory allocation errors
 */
boolResult fun_config_remove_ini(Config *config, String key);

/*
 * Record returned by the line-numbered INI scanner.
 *
 * ENTRY records carry parsed key and value (trimmed/unquoted, bounded by
 * CONFIG_INI_KEY_MAX / CONFIG_INI_VALUE_MAX) and a duplicate flag set for every
 * later occurrence of the same key (case-sensitive). IGNORED records carry a
 * reason and NULL key/value. Every record has a 1-based physical line number.
 *
 * key and value point into the scanner's callback-scoped storage and are valid
 * only until the visitor returns; copy them to keep the bytes. Ignored ENTRY
 * reasons and bounds follow the reader's parsing and CRLF/NUL/cap rules.
 */
typedef enum {
	FUN_CONFIG_INI_RECORD_ENTRY = 0,
	FUN_CONFIG_INI_RECORD_IGNORED,
} FunConfigIniRecordKind;

typedef enum {
	FUN_CONFIG_INI_IGNORED_BLANK = 0,
	FUN_CONFIG_INI_IGNORED_COMMENT,
	FUN_CONFIG_INI_IGNORED_MALFORMED,
	FUN_CONFIG_INI_IGNORED_EMPTY_KEY,
	FUN_CONFIG_INI_IGNORED_KEY_TOO_LONG,
	FUN_CONFIG_INI_IGNORED_VALUE_TOO_LONG,
	FUN_CONFIG_INI_IGNORED_LINE_TOO_LONG,
} FunConfigIniIgnoredReason;

typedef struct {
	FunConfigIniRecordKind kind;
	size_t line; /* 1-based physical line number */
	String key; /* ENTRY: parsed key; NULL for IGNORED */
	String value; /* ENTRY: parsed value; NULL for IGNORED */
	bool duplicate; /* ENTRY: earlier entry has same key */
	FunConfigIniIgnoredReason reason; /* IGNORED reason */
} FunConfigIniLine;

/*
 * Visitor callback for fun_config_for_each_ini_line().
 *
 * key and value are only valid until the callback returns; copy them if they
 * must outlive the callback. Return true to continue, false to stop early
 * (early stop is not an error).
 */
typedef bool (*FunConfigIniLineFn)(const FunConfigIniLine *line, void *context);

/*
 * Stream every physical line of the INI file in file order with 1-based line
 * numbers.
 *
 * The scanner is an independent read-only pass: it opens nothing at init and
 * lazily opens the current captured path on each call. It does not read or
 * mutate the Config's lazy stream, cache, sticky error or retired pointers.
 * A missing, linked, non-regular or uncaptured path is treated as absent
 * (success with zero records, non-blocking). Open, stream-setup, read, close
 * and duplicate-tracking allocation errors are returned unchanged; the count
 * is the number of records delivered before the error. The scanner's handle is
 * closed on every return path (a close failure is reported only when no
 * earlier error exists).
 *
 * Parsing shares the reader's bounds (CONFIG_INI_KEY_MAX, CONFIG_INI_VALUE_MAX,
 * CONFIG_INI_LINE_MAX resync), CONFIG_INI_MAX_BYTES cap, CRLF handling and
 * NUL-as-EOF semantics. Duplicate keys are reported in file order rather than
 * collapsed; return false from each to stop early, in which case result.value
 * includes the stopping record.
 *
 * @param config   Pointer to Config (must not be NULL).
 * @param each     Callback invoked once per record (must not be NULL).
 * @param context  Caller pointer passed unchanged to each callback (may be NULL).
 *
 * @return size_tResult.value = number of records delivered, including a
 *         stopping record; on error, records delivered before the error.
 *         Error codes: ERROR_CODE_NULL_POINTER, open/stream/read/close errors,
 *         memory allocation errors, ERROR_CODE_HASHMAP_FULL.
 */
CanReturnError(size_t)
	fun_config_for_each_ini_line(Config *config, FunConfigIniLineFn each,
								 void *context);

/*
 * Validation issue returned by fun_config_validate_ini().
 *
 * kind is DUPLICATE_KEY for each later occurrence of a repeated key (key is
 * that repeated key) or the matching problem ignored line (MALFORMED_LINE,
 * EMPTY_KEY, KEY_TOO_LONG, VALUE_TOO_LONG, LINE_TOO_LONG) with key NULL. line
 * is the 1-based physical line number so callers can format
 * "fun.ini:<line>: ...". Blank and comment lines are not issues.
 */
typedef enum {
	FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY = 0,
	FUN_CONFIG_INI_ISSUE_MALFORMED_LINE,
	FUN_CONFIG_INI_ISSUE_EMPTY_KEY,
	FUN_CONFIG_INI_ISSUE_KEY_TOO_LONG,
	FUN_CONFIG_INI_ISSUE_VALUE_TOO_LONG,
	FUN_CONFIG_INI_ISSUE_LINE_TOO_LONG,
} FunConfigIniIssueKind;

typedef struct {
	FunConfigIniIssueKind kind;
	size_t line; /* 1-based physical line number */
	String key; /* duplicate issue: repeated key; NULL otherwise */
} FunConfigIniIssue;

/*
 * Visitor callback for fun_config_validate_ini().
 *
 * issue->key is only valid until the callback returns; copy it to keep it.
 * Return true to continue, false to stop early (early stop is not an error).
 */
typedef bool (*FunConfigIniIssueFn)(const FunConfigIniIssue *issue,
									void *context);

/*
 * Validate the INI file, reporting duplicate keys and problem ignored lines
 * in file order with 1-based line numbers.
 *
 * A thin filter over fun_config_for_each_ini_line(): duplicates are reported
 * on each later occurrence only, malformed/empty-key/overlong lines become
 * issues, and blank/comment lines are skipped. Lazy open, absence handling,
 * handle closing, error pass-through and complete isolation from the Config's
 * lazy stream/cache/sticky state match the scanner. Returning false stops early
 * successfully with result.value including the stopping issue. On error,
 * result.value is the number of issues delivered before the error.
 *
 * @param config   Pointer to Config (must not be NULL).
 * @param each     Callback invoked once per issue (must not be NULL).
 * @param context  Caller pointer passed unchanged to each callback (may be NULL).
 *
 * @return size_tResult.value = number of issues delivered. Error codes:
 *         ERROR_CODE_NULL_POINTER and every scanner error unchanged (open,
 *         stream setup, read, close, allocation, ERROR_CODE_HASHMAP_FULL).
 */
CanReturnError(size_t)
	fun_config_validate_ini(Config *config, FunConfigIniIssueFn each,
							void *context);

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
 * The INI source is lazily opened and drained to complete (EOF, byte cap or
 * absence) before the walk starts, even when the visitor stops early or the
 * stream was already complete. Only INI entries are visited; values supplied
 * through the command line (--config:key=value) or environment (APPNAME_KEY)
 * are excluded. Lines the INI parser ignores (blank lines, comments, malformed
 * lines) are absent. Iteration order is unspecified. The Config must not be
 * modified or destroyed during the walk; calling fun_config_destroy() from the
 * callback frees the storage being walked. The map's key/value pointer pairs
 * are snapshotted before any visitor is called, so read-only accessors (for
 * example fun_config_get_string() or fun_config_has()) may be called from the
 * visitor even if they trigger an in-place modification reset; the walk still
 * visits the pre-walk snapshot pointers, which stay valid until destroy.
 *
 * On a snapshot allocation failure the result carries the allocation error with
 * value zero and the visitor is not called.
 *
 * Keys and values are owned by the Config and remain valid until
 * fun_config_destroy(); this lifetime also holds for key and value pointers
 * from an earlier INI snapshot after an in-place modification reset, because
 * old buffers are retired until destroy. Copy them if they must outlive the
 * Config.
 *
 * On a lazy open/drain failure the result carries that error with value zero
 * and the visitor is not called.
 *
 * @param config   Pointer to Config (must not be NULL).
 * @param each     Callback invoked once per pair (must not be NULL).
 * @param context  Caller pointer passed unchanged to each callback (may be NULL).
 *
 * @return size_tResult.value = number of pairs visited, including the pair on
 *         which the callback returned false.
 *         Error codes: ERROR_CODE_NULL_POINTER, ERROR_CODE_CONFIG_PARSE_ERROR
 *         (forged map layout), lazy INI file/stream/stamp/parse/allocation
 *         errors.
 */
CanReturnError(size_t)
	fun_config_for_each_ini(Config *config, FunConfigIniEachFn each,
							void *context);

/*
 * Free all resources held by the Config, closing any open lazy INI handle.
 *
 * If closing the lazy handle fails and FileHandle.is_open remains true, the
 * error is reported; maps, retired buffers and the path are released while the
 * lazy stream with its open handle stays in Config.ini_stream so a later
 * fun_config_destroy() retries the close. If close fails after resetting the
 * handle (FileHandle.is_open false), all resources including the stream are
 * released and the error is reported with no retry. On success all resources
 * are freed. After a successful destroy the Config is invalid.
 *
 * Re-initialisation means destroy-then-init on the same Config or a fresh
 * Config; never call fun_config_init() on a live Config. Passing NULL is a
 * no-op returning success.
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
