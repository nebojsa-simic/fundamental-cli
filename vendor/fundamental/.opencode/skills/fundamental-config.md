---
name: fundamental-config
description: Configuration with Fundamental Library - load, cascade, get values
license: MIT
compatibility: Complements fundamental-expert skill
metadata:
  author: fundamental-library
  version: "1.0"
  category: configuration
  related: fundamental-console, fundamental-string
---

# Fundamental Library - Configuration Skill

I provide copy-paste examples for configuration management using the Fundamental Library.

---

## Quick Reference

| Task | Function | Example |
|------|----------|---------|
| Init config | `fun_config_init()` | See below |
| Destroy config | `fun_config_destroy()` | See below |
| Get string | `fun_config_get_string()` | See below |
| Get int | `fun_config_get_int()` | See below |
| Get bool | `fun_config_get_bool()` | See below |
| Get with default | `fun_config_get_*_or_default()` | See below |
| Enumerate INI keys | `fun_config_for_each_ini()` | See below |
| Persist one key | `fun_config_set_ini()` | See below |
| Remove a key | `fun_config_remove_ini()` | See below |
| Scan INI lines | `fun_config_for_each_ini_line()` | See below |
| Validate INI | `fun_config_validate_ini()` | See below |

**Cascade Priority (highest to lowest):**
1. CLI arguments (`--config:key=value`)
2. Environment variables (`APPNAME_KEY=value`)
3. INI file (`{executable_dir}/{app_name}.ini`)

---

## Task: Initialize Configuration

Initialize a caller-owned `Config` with cascading sources.

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"

int config_init_example(int argc, const char **argv)
{
    Config config = { 0 };

    // Initialise config (cascade: CLI -> env -> INI); pass argc/argv to parse
    // --config: and to resolve identity when app_name is NULL.
    ErrorResult init_error = fun_async_await_result(
        fun_config_init(&config, "myapp", argc, argv), -1);
    if (fun_error_is_error(init_error)) {
        fun_console_error_line("Failed to load configuration");
        return 1;
    }

    // Use config...

    // Cleanup (closes any open lazy INI handle; on a close error that
    // leaves FileHandle.is_open true, call destroy again to retry the close)
    voidResult destroyed = fun_config_destroy(&config);
    (void)destroyed;
    return 0;
}
```

**App identity and environment prefix:**
- A non-NULL, non-empty `app_name` shorter than `CONFIG_APP_NAME_MAX` is used
  directly. Empty or overlong names (length `>= CONFIG_APP_NAME_MAX`) return
  `ERROR_CODE_CONFIG_INVALID_APP_NAME`; names are never truncated. A NULL
  `Config` returns `ERROR_CODE_NULL_POINTER`.
- A NULL `app_name` resolves identity as `FUNDAMENTAL_APP_NAME` (read in full;
  overlong values are rejected with `ERROR_CODE_CONFIG_INVALID_APP_NAME`, empty
  ones fall through to argv), else `basename(argv[0])` with directory and
  trailing `.exe` stripped (length judged after stripping; overlong basenames
  are rejected), else no identity. With no identity there is no INI file, no
  environment prefix, and only `--config:` values are read.
- The environment prefix uppercases the app name and turns every character not
  in `[A-Za-z0-9]` into `_` (`fundamental-cli` -> `FUNDAMENTAL_CLI_`). Keys keep
  the dot-to-underscore uppercase transform. The transformed name is built at
  full length (no 512-byte truncation); allocation failure propagates.
- The INI file is loaded lazily. Initialization only captures and validates the
  INI path and creates an empty INI map; it does not open or read the file and
  reports no INI open/read failure. The first INI-consulting accessor (a lookup
  or enumeration that reaches the INI source and misses the cache) allocates
  `ConfigIniStream` state, opens the current path and pumps the incremental
  lexer through the handle/stream APIs up to `CONFIG_INI_MAX_BYTES` (2 MiB).
  CLI and environment hits never open or touch the INI source. Entries are
  bounded by `CONFIG_INI_KEY_MAX` (256) and `CONFIG_INI_VALUE_MAX` (2048),
  overlong key/value lines are ignored whole, and duplicate keys keep the first
  value silently. A missing, symlink or non-regular INI path yields zero pairs
  without error.
- Getter lookups stop pumping as soon as the requested key is stored, or at
  EOF, absence or the byte cap. `fun_config_has()` and
  `fun_config_for_each_ini()` drain any INI-consulted stream to complete (EOF,
  byte cap or absence) before reporting; `has()` on a cached INI key still
  drains. A CLI/environment hit short-circuits before INI.
- Lazy failures move to accessor time and stay sticky until
  re-initialisation, an in-place modification reset, or a successful
  `fun_config_set_ini()` / `fun_config_remove_ini()`: INI open/read, stream I/O,
  change-stamp query, parse
  and entry-allocation failures. A getter INI cache hit returns its cached
  value despite a sticky failure; getter misses and INI-consulted
  `has()`/`for_each_ini()` return the sticky failure (on drain failure `has()`
  returns false with the error and `for_each_ini()` returns the error with
  value zero and calls no visitor). `ConfigIniStream` allocation failures and
  guard-reset allocation failures are not stored sticky and are retried by a
  later accessor; a reset-allocation failure is returned even from a cache hit
  or with a sticky failure present, leaving old cache/handle/stream/stamp state
  intact.
- While the lazy handle is open, a best-effort change stamp (file size,
  modification/change time) guards against in-place edits: a mismatch retires
  the old cache and replays from byte 0 with at most 3 reloads per accessor
  call (`CONFIG_INI_GUARD_MAX_RESTARTS`); a 4th required reset returns sticky
  `ERROR_CODE_FILE_IO_FAILED`. Atomic replacement/rename/delete keeps the open
  object's old snapshot. Same-size rewrites within timestamp granularity and
  post-write in-place changes while the handle is closed may be undetected; on
  WSL2 drvfs, `fstat` of an fd after a rename may report the replacement's
  metadata while the old fd still reads old bytes (non-native filesystem
  caveat; tests use same-size replacement snapshots). Retired key/value buffers
  from resets stay alive until `fun_config_destroy()`, so key and value
  pointers returned by getters or `fun_config_for_each_ini()` remain valid
  until destroy.
- Portable INI path limits apply on all platforms: when the `{app_name}.ini`
  filename component exceeds 255 bytes (`CONFIG_INI_FILENAME_MAX`) or the raw
  concatenated full path `strlen(exe_dir) + separator + strlen(app_name) + 4`
  (where separator is omitted when `exe_dir` already ends in `/` or `\`) is at
  least 260 bytes (`CONFIG_INI_PATH_MAX`), computed before `Path` parsing,
  rendering or normalization, INI loading and path capture are skipped. Init
  still succeeds, the full app name is used for environment-prefix lookups,
  `ini_path_valid` stays false with an empty path buffer, and
  `fun_config_set_ini()` returns `ERROR_CODE_CONFIG_INI_NOT_FOUND`.
- CLI and environment values are stored as owned per-entry copies and are
  lossless up to platform environment limits: there is no 1024-byte lookup
  buffer truncation and no Linux 64 KiB `/proc/self/environ` cap. Environment
  lookup failures propagate as `ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED` (or the
  allocation error) from initialization and from getters; they are never
  hidden by falling back to INI.
- Initialization propagates errors: invalid app name, environment identity
  lookup failures, CLI parse errors and allocation errors outside INI. It does
  not report INI open/read failures; those are reported by the first
  INI-consulting accessor. On failure the `Config` is zeroed and partial state
  is released.
- Re-initialisation means destroy-then-init on the same `Config`, or a fresh
  `Config`; never call `fun_config_init()` on a live `Config` without
  destroying it first.
- `fun_config_destroy()` closes any open lazy INI handle. If close fails while
  `FileHandle.is_open` remains true, it reports the error, releases maps,
  retired buffers and the path, and keeps `Config.ini_stream` with the open
  handle so a later destroy retries close; a later destroy whose close succeeds
  frees the stream. If close fails after resetting the handle
  (`FileHandle.is_open` false), it frees retired buffers, the stream, maps and
  path and reports the error without retrying close. `NULL` is a no-op
  success.

**What gets loaded:**
- CLI: `./myapp --config:database.host=localhost`
- Env: `MYAPP_DATABASE_HOST=localhost`
- INI: `{executable_dir}/myapp.ini`

---

## Task: Get Required String Value

Get a required string configuration value.

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"

void required_string_example(Config *config)
{
    // Required value - explicit error check
    StringResult host_result = fun_config_get_string(config, "database.host");
    
    if (fun_error_is_error(host_result.error)) {
        fun_console_error_line("database.host is required");
        return;  // or exit
    }
    
    const char *host = host_result.value;
    fun_console_write("Connecting to: ");
    fun_console_write_line(host);
}
```

**Key Points:**
- Required values should have explicit error handling
- Inform user which required value is missing
- Consider exiting if required config is absent
- Only `ERROR_CODE_CONFIG_KEY_NOT_FOUND` means "absent"; environment lookup
  errors (`ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED`), sticky lazy INI failures
  (file/stream/stamp/parse/entry-allocation errors), allocation/hash-map errors
  and `ERROR_CODE_NULL_POINTER` are returned as-is with `value == NULL`
- `fun_config_has()` reports a missing key as `false` with no error, and every
  other lookup error (including a sticky lazy INI failure or drain failure) as
  `false` with that error propagated

---

## Task: Get Optional Value with Default

Get an optional value with a sensible default.

```c
#include "fundamental/config/config.h"

void optional_with_default_example(Config *config)
{
    // Optional int with default
    int64_t port = fun_config_get_int_or_default(
        config, "database.port", 5432);
    
    // Optional bool with default
    bool debug = fun_config_get_bool_or_default(
        config, "debug.enabled", false);
    
    // Optional string with default
    StringResult log_level_result = fun_config_get_string_or_default(
        config, "logging.level", "info");
    const char *log_level = log_level_result.value;
}
```

**Common Defaults:**
```c
int64_t timeout = fun_config_get_int_or_default(config, "timeout", 30);
bool ssl = fun_config_get_bool_or_default(config, "ssl.enabled", true);
int64_t max_connections = fun_config_get_int_or_default(config, "pool.max", 10);
```

**Key Points:**
- The `*_or_default()` wrappers substitute the default **only** when the key
  is absent (`ERROR_CODE_CONFIG_KEY_NOT_FOUND`).
- Parse errors (`ERROR_CODE_CONFIG_PARSE_ERROR`), environment lookup failures
  (`ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED`), allocation/hash-map errors and
  `ERROR_CODE_NULL_POINTER` are returned unchanged; the default is not returned.
- Note that `fun_config_get_int_or_default()` / `fun_config_get_bool_or_default()`
  return the result struct (`int64_tResult` / `boolResult`), not a bare value;
  check `.error` if you need to distinguish errors from a real value.

---

## Task: Config Cascade Explained

Understanding the cascade priority.

```ini
# File: {executable_dir}/myapp.ini
# The dialect is flat: section headers are ignored/decorative.
database.host = localhost
database.port = 5432
debug.enabled = false
```

```bash
# Environment (overrides INI)
export MYAPP_DATABASE_HOST=production.db.example.com

# CLI (overrides everything)
./myapp --config:database.host=cli-override --config:debug.enabled=true
```

**Final values:**
- `database.host` = `cli-override` (from CLI)
- `database.port` = `5432` (from INI)
- `debug.enabled` = `true` (from CLI)

**Code to read:**
```c
StringResult host = fun_config_get_string(config, "database.host");
// Returns "cli-override"

int64_t port = fun_config_get_int_or_default(config, "database.port", 3306);
// Returns 5432

bool debug = fun_config_get_bool_or_default(config, "debug.enabled", false);
// Returns true
```

---

## Task: Get Different Value Types

Get various configuration value types.

```c
#include "fundamental/config/config.h"

void get_all_types_example(Config *config)
{
    // String
    StringResult str = fun_config_get_string(config, "database.host");
    if (fun_error_is_ok(str.error)) {
        const char *host = str.value;
    }
    
    // Integer
    int64_t port = fun_config_get_int_or_default(config, "database.port", 5432);
    
    // Boolean (true/false, yes/no, 1/0)
    bool debug = fun_config_get_bool_or_default(config, "debug", false);
    
    // Double
    // (if available in your version)
    // double threshold = fun_config_get_double_or_default(config, "threshold", 0.5);
}
```

**Boolean Parsing:**
- `true`, `yes`, `1` → `true`
- `false`, `no`, `0` → `false`

---

## Task: Nested Configuration Keys

Nested keys are expressed with dots in a flat INI file. Section headers are
ignored by the parser, so do not rely on them.

```ini
# INI file format (flat key=value; dots express hierarchy)
database.host = localhost
database.port = 5432
database.connection.timeout = 30
database.connection.retries = 3
logging.level = info
logging.file = /var/log/myapp.log
```

```c
// Access with dot notation
StringResult host = fun_config_get_string(config, "database.host");
int64_t port = fun_config_get_int_or_default(config, "database.port", 5432);
int64_t timeout = fun_config_get_int_or_default(config, "database.connection.timeout", 30);
int64_t retries = fun_config_get_int_or_default(config, "database.connection.retries", 3);
StringResult level = fun_config_get_string(config, "logging.level");
```

---

## Task: Enumerate Keys Loaded from the INI File

Visit every key/value pair from the INI source. CLI (`--config:...`) and
environment values are excluded, and iteration order is unspecified.

Keys and values are owned per-entry copies in the `Config`: they stay valid
until `fun_config_destroy()`, so copy anything that must outlive the config.

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"

typedef struct {
    int count;
} KeyCounter;

/* Return true to continue, false to stop early (still a successful result) */
static bool print_key(String key, String value, void *context)
{
    (void)value;
    KeyCounter *counter = (KeyCounter *)context;
    counter->count++;
    fun_console_write_line(key);
    return true;
}

void list_ini_keys_example(Config *config)
{
    KeyCounter counter = { 0 };
    size_tResult walk = fun_config_for_each_ini(config, print_key, &counter);

    if (fun_error_is_ok(walk.error)) {
        // walk.value == counter.count == number of pairs visited
    }
}
```

**Key Points:**
- Only INI entries are visited; cascade lookups are not affected.
- Comments, blank lines and malformed lines are simply absent.
- NULL `config` or NULL callback returns `ERROR_CODE_NULL_POINTER`.
- Do not modify or destroy the `Config` during the walk.
- The INI stream is lazily opened and drained to complete (EOF, byte cap or
  absence) before the walk starts, even when the visitor stops early; on a lazy
  open/drain failure the result carries that error with value zero and no
  visitor is called.
- The key/value pointer pairs are snapshotted before any visitor runs, so
  read-only accessors such as `fun_config_get_string()` or `fun_config_has()`
  may be called from the visitor even if they trigger an in-place modification
  reset; the walk still visits the pre-walk snapshot. A snapshot allocation
  failure returns the allocation error with value zero and calls no visitor.
- Key and value pointers, including pointers captured before an in-place
  modification reset, remain valid until `fun_config_destroy()`.
- Keys/values are untrusted text: the parser preserves control bytes, so escape
  them before printing to a terminal or log.

---

## Task: Persist a Key Back to the INI File

`fun_config_set_ini()` updates one key in the file the Config was loaded from,
or appends the key when no line matches. Only the value token changes: comments,
indentation, spacing, other lines and line endings are preserved. The result
value says which happened (`true` = existing line updated, `false` = appended).

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"

void bump_dependency_version(Config *config)
{
    boolResult written = fun_config_set_ini(
        config, "fundamental", "github:owner/repo@v2#sha256=bb");

    if (fun_error_is_ok(written.error)) {
        if (written.value) {
            fun_console_write_line("updated the existing line");
        } else {
            fun_console_write_line("appended a new line");
        }
    } else if (written.error.code == ERROR_CODE_CONFIG_INI_NOT_FOUND) {
        fun_console_write_line("no INI file: a write never creates one");
    } else {
        fun_console_write_line(written.error.message);
    }
}
```

**Key Points:**
- The write never creates the INI file: a missing or deleted file returns
  `ERROR_CODE_CONFIG_INI_NOT_FOUND` and leaves the directory untouched.
- Writes are streamed and atomic: the source is transformed in 4 KiB chunks
  into an exclusively created same-directory temporary file
  (`.funi-<pid>-<attempt>.tmp`, up to 64 attempts), flushed, and atomically
  substituted for the target. There is no 64 KiB write cap; files and results
  larger than `CONFIG_INI_MAX_BYTES` (2 MiB, the read/parse cap) can still be
  written.
- Every matching line is updated when a key is duplicated, so the written value
  reads back through the reader's first-wins semantics. Only differing raw
  value tokens change; formatting, comments, line endings and bytes after a
  NUL are preserved. Writing a value that already reads back identically is a
  no-op (no temporary file, no directory write permission needed).
- Write matching uses raw line rules, not the reader's key/value/line bounds:
  overlong-key lines stay reader-invisible but can still be rewritten; an
  overlong value/line shortened within bounds may become readable.
- A changed write requires write permission on the target's directory. A
  temporary path whose directory prefix plus the attempt's actual basename
  reaches `CONFIG_INI_PATH_MAX` (260) is rejected with
  `ERROR_CODE_CONFIG_INI_WRITE_FAILED` on every platform.
- Rejected input (`ERROR_CODE_CONFIG_PARSE_ERROR`): empty or whitespace-padded
  keys, a key containing `=` or CR/LF or starting with `;`/`#`, and values with
  leading/trailing space or tab or CR/LF.
- Failures before replacement leave the target byte-identical and remove the
  temporary file. Windows uses `ReplaceFileW` (preserving attributes and ACLs).
  Linux preserves the target's `st_mode & 07777` bits and best-effort `fchown`
  (an unprivileged replacement changes owner to the caller), fsyncs the
  temporary file before rename and the target directory after rename.
  Unsupported directory-sync errors (`EINVAL`, `ENOTSUP`/`EOPNOTSUPP`,
  `ENOSYS`) are tolerated; other sync errors report
  `ERROR_CODE_CONFIG_INI_WRITE_FAILED` even though the target already holds the
  complete rewritten file, and retrying is a no-op that does not sync again.
- A successful write invalidates the lazy INI stream: with no lazy stream yet
  the first later lookup reads the post-write file; an open lazy handle is
  closed first; a complete or absent cache stays complete and keeps returning
  old cached values; an incomplete cache keeps cached pairs first-wins and
  reopens the post-write path on the next miss; a sticky lazy error is cleared.
  Failed writes leave stream, cache and position untouched.
- A close error while invalidating returns that close error with
  `boolResult.value == false`. If `FileHandle.is_open` remains true, the close
  error becomes sticky and invalidation aborts with stream/handle/cache/position
  intact (a later successful write retries the close); if the close reset the
  handle closed, invalidation completes and clears sticky without retrying close
  on the already-closed handle.
- The in-memory snapshot is stale after a write: call destroy-then-init (or
  use a fresh `Config`) to observe the new value. Because a successful write
  closes the lazy handle, a later external in-place change is undetected until
  reopen or re-initialisation.

---

## Task: Remove a Key from the INI File

`fun_config_remove_ini()` deletes every line matching a key from the INI file
the Config was loaded from. The result value says whether anything was removed
(`true` = at least one line removed, `false` = no matching line).

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"

void remove_dependency_example(Config *config)
{
    boolResult removed = fun_config_remove_ini(config, "fundamental");

    if (fun_error_is_ok(removed.error)) {
        if (removed.value) {
            fun_console_write_line("removed every matching line");
        } else {
            fun_console_write_line("no matching line (byte-identical no-op)");
        }
    } else if (removed.error.code == ERROR_CODE_CONFIG_INI_NOT_FOUND) {
        fun_console_write_line("no INI file: remove never creates one");
    } else if (removed.error.code == ERROR_CODE_CONFIG_PARSE_ERROR) {
        fun_console_write_line("key cannot be represented in the INI dialect");
    } else {
        fun_console_error_line(removed.error.message);
    }
}
```

**Key Points:**
- Every matching line is removed together with its line ending (CRLF removes
  its full `\r\n`); an unterminated final matching line loses only its own
  bytes and leaves the preceding line's ending intact. Removing the last line
  leaves an existing empty file.
- Matching uses the same raw-line rules as `fun_config_set_ini()`: prefix keys
  such as `fundamental_extra`, comments and malformed lines never match;
  overlong-key lines can still be matched and removed.
- Unmatched bytes are preserved in order, including comments, blank lines,
  indentation, spacing, trailing whitespace, mixed CRLF/LF endings and bytes
  after a NUL byte. No whole-file buffer is used.
- A no-match call succeeds with `value == false` before any temporary file is
  created: the file stays byte-identical and no directory write permission is
  needed. A changed removal uses the same atomic streaming replacement,
  `.funi-<pid>-<attempt>.tmp` temporary naming, metadata/ACL rules and directory
  sync as `fun_config_set_ini()`.
- Errors follow the same contract: `ERROR_CODE_NULL_POINTER` (NULL Config or
  key), `ERROR_CODE_CONFIG_PARSE_ERROR` (dialect-invalid key: empty, whitespace
  padded, containing `=` or CR/LF, starting with `;`/`#`),
  `ERROR_CODE_CONFIG_INI_NOT_FOUND` (missing, linked or uncaptured path) and
  `ERROR_CODE_CONFIG_INI_WRITE_FAILED` (non-regular target such as a directory
  or FIFO, and read/stream/temp/validation/replacement/post-replacement
  failures). Failures before replacement leave the target byte-identical with no
  temporary file; a post-replacement sync or source-close failure returns
  `ERROR_CODE_CONFIG_INI_WRITE_FAILED` with `value == false` even though the
  target already holds the complete result.
- A successful remove (including a no-match `false`) invalidates the lazy INI
  stream exactly like a successful `fun_config_set_ini()`: an open handle is
  closed, complete/absent caches stay stale, an incomplete cache reopens the
  post-removal file on the next miss, and a sticky lazy error is cleared.
  Failed removals leave stream, cache and position untouched; close failures
  match `fun_config_set_ini()`.

---

## Task: Scan INI Lines with Line Numbers

`fun_config_for_each_ini_line()` streams every physical line of the INI file
in file order with its 1-based line number, including duplicates and ignored
lines that `fun_config_for_each_ini()` hides.

```c
#include "fundamental/config/config.h"
#include "fundamental/string/string.h"

typedef struct {
    size_t records;
    size_t entries;
    size_t ignored;
} ScanSummary;

/* Return true to continue, false to stop early (still a successful result) */
static bool visit_line(const FunConfigIniLine *line, void *context)
{
    ScanSummary *summary = (ScanSummary *)context;
    summary->records++;

    if (line->kind == FUN_CONFIG_INI_RECORD_ENTRY) {
        summary->entries++;
        /* key and value are valid only until this callback returns. Copy
           them if they must outlive the callback. */
        char key_copy[CONFIG_INI_KEY_MAX + 1];
        char value_copy[CONFIG_INI_VALUE_MAX + 1];
        voidResult key_ok = fun_string_copy(line->key, key_copy,
                                            sizeof(key_copy));
        voidResult value_ok = fun_string_copy(line->value, value_copy,
                                              sizeof(value_copy));
        (void)key_ok;
        (void)value_ok;
        if (line->duplicate) {
            /* line->line is the 1-based line of the later occurrence */
        }
    } else {
        summary->ignored++;
        switch (line->reason) {
        case FUN_CONFIG_INI_IGNORED_BLANK:
        case FUN_CONFIG_INI_IGNORED_COMMENT:
        case FUN_CONFIG_INI_IGNORED_MALFORMED:
        case FUN_CONFIG_INI_IGNORED_EMPTY_KEY:
        case FUN_CONFIG_INI_IGNORED_KEY_TOO_LONG:
        case FUN_CONFIG_INI_IGNORED_VALUE_TOO_LONG:
        case FUN_CONFIG_INI_IGNORED_LINE_TOO_LONG:
            break;
        }
    }
    return true;
}

void scan_ini_example(Config *config)
{
    ScanSummary summary = { 0 };
    size_tResult scan =
        fun_config_for_each_ini_line(config, visit_line, &summary);

    if (fun_error_is_ok(scan.error)) {
        /* scan.value == summary.records: number of records delivered,
           including the stopping record when the callback returns false */
    }
}
```

**Key Points:**
- ENTRY records carry parsed, trimmed/unquoted `key` and `value` (bounded by
  `CONFIG_INI_KEY_MAX` / `CONFIG_INI_VALUE_MAX`) and a `duplicate` flag set on
  every later occurrence of the same key (case-sensitive, in file order rather
  than first-wins collapsed).
- IGNORED records carry one `reason`: `BLANK`, `COMMENT`, `MALFORMED` (no `=`),
  `EMPTY_KEY`, `KEY_TOO_LONG`, `VALUE_TOO_LONG` or `LINE_TOO_LONG`. A CRLF-only
  line is `BLANK`; a final unterminated `key = value\r` is an ENTRY with value
  `value`; a lone `\r` or spaces + `\r` is `MALFORMED`.
- Parsing shares the reader's bounds, `CONFIG_INI_LINE_MAX` discard/resync,
  `CONFIG_INI_MAX_BYTES` (2 MiB) cap, CRLF handling and NUL-as-EOF semantics.
  Line numbers cover discarded overlong lines, a final whitespace-only line
  (one `BLANK` record) and an overlong unterminated final line.
- `key`/`value` are callback-scoped: valid only until the visitor returns; copy
  them to keep them. Returning `false` stops early successfully; `scan.value`
  includes the stopping line.
- This is an independent read-only lazy pass: it opens nothing at init, opens
  the current captured path on each call, treats missing/linked/non-regular or
  uncaptured paths as absent (zero records, success) and never reads or
  mutates the Config's lazy stream, cache, sticky error or retired INI
  pointers. Its handle is closed on every return path.
- `ERROR_CODE_NULL_POINTER` for NULL `config`/visitor; open, stream-setup, read,
  close, allocation and hash-map errors pass through with `scan.value` equal to
  the records delivered before the error (a close failure is reported only
  when no earlier error exists).

---

## Task: Validate an INI File and Report `fun.ini:<line>: ...`

`fun_config_validate_ini()` filters the scanner into issues: duplicate keys on
each later occurrence and problem ignored lines (malformed, empty key, overlong
key/value/line). Blank and comment lines are not issues.

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"
#include "fundamental/string/string.h"

typedef struct {
    size_t issues;
} ValidationReport;

/* Return true to continue, false to stop early (still a successful result) */
static bool report_issue(const FunConfigIniIssue *issue, void *context)
{
    ValidationReport *report = (ValidationReport *)context;
    report->issues++;

    char message[320];
    if (issue->kind == FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY) {
        StringTemplateParam params[] = {
            { "line", { .intValue = (int64_t)issue->line } },
            { "key", { .stringValue = issue->key } },
        };
        voidResult formatted = fun_string_template(
            "fun.ini:#{line}: duplicate key ${key}", params, 2,
            message, sizeof(message));
        if (fun_error_is_ok(formatted.error))
            fun_console_error_line(message);
    } else {
        const char *kind = "invalid line";
        switch (issue->kind) {
        case FUN_CONFIG_INI_ISSUE_MALFORMED_LINE:
            kind = "malformed line";
            break;
        case FUN_CONFIG_INI_ISSUE_EMPTY_KEY:
            kind = "empty key";
            break;
        case FUN_CONFIG_INI_ISSUE_KEY_TOO_LONG:
            kind = "key too long";
            break;
        case FUN_CONFIG_INI_ISSUE_VALUE_TOO_LONG:
            kind = "value too long";
            break;
        case FUN_CONFIG_INI_ISSUE_LINE_TOO_LONG:
            kind = "line too long";
            break;
        case FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY:
            break;
        }
        StringTemplateParam params[] = {
            { "line", { .intValue = (int64_t)issue->line } },
            { "kind", { .stringValue = kind } },
        };
        voidResult formatted = fun_string_template(
            "fun.ini:#{line}: ${kind}", params, 2, message,
            sizeof(message));
        if (fun_error_is_ok(formatted.error))
            fun_console_error_line(message);
    }
    return true;
}

void validate_ini_example(Config *config)
{
    ValidationReport report = { 0 };
    size_tResult result =
        fun_config_validate_ini(config, report_issue, &report);

    if (fun_error_is_ok(result.error)) {
        /* result.value == report.issues == number of issues delivered */
    }
}
```

**Key Points:**
- `FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY` is reported once per later duplicate
  occurrence with that occurrence's 1-based `line` and the repeated `key`; the
  first occurrence produces no issue. Third and later duplicates are reported
  again. Cascade reads still keep the first value silently.
- `MALFORMED_LINE`, `EMPTY_KEY`, `KEY_TOO_LONG`, `VALUE_TOO_LONG` and
  `LINE_TOO_LONG` mirror the scanner's IGNORED reasons; `BLANK` and `COMMENT`
  are skipped. All non-duplicate issues have `key == NULL`.
- Format messages from `issue->line`, `issue->kind` and `issue->key` (for
  duplicates); `issue->key` is callback-scoped and must be copied to survive
  the callback. Using `fun_string_template("fun.ini:#{line}: ...", ...)` keeps
  number formatting in the string module.
- Same lazy open, absence handling, handle closing, read-only isolation and
  error pass-through as `fun_config_for_each_ini_line()`: missing, linked,
  non-regular or uncaptured paths yield zero issues and success; open, setup,
  read, close, allocation and hash-map errors pass through with `result.value`
  equal to the issues delivered before the error. Null `config`/visitor
  returns `ERROR_CODE_NULL_POINTER`.
- Returning `false` from the visitor stops early successfully and
  `result.value` includes the stopping issue. A clean file reports zero issues
  and never invokes the visitor.

---

## Complete Example

```c
#include "fundamental/config/config.h"
#include "fundamental/console/console.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

int main(int argc, const char **argv)
{
    // Initialise configuration (CLI args are optional; pass 0/NULL to skip)
    Config config = { 0 };
    ErrorResult init_error = fun_async_await_result(
        fun_config_init(&config, "myapp", argc, argv), -1);
    if (fun_error_is_error(init_error)) {
        fun_console_error_line("Failed to load configuration");
        return 1;
    }

    // Required config - must exist
    StringResult host_result = fun_config_get_string(&config, "database.host");
    if (fun_error_is_error(host_result.error)) {
        fun_console_error_line("ERROR: database.host is required");
        fun_console_error_line("Set via: --config:database.host=VALUE");
        fun_console_error_line("     or: export MYAPP_DATABASE_HOST=VALUE");
        fun_console_error_line("     or: add database.host=VALUE to myapp.ini");
        fun_config_destroy(&config);
        return 1;
    }

    // Optional config with defaults
    int64_t port = fun_config_get_int_or_default(&config, "database.port", 5432);
    bool debug = fun_config_get_bool_or_default(&config, "debug.enabled", false);
    int64_t timeout = fun_config_get_int_or_default(&config, "database.timeout", 30);

    // Build connection string
    MemoryResult mem_result = fun_memory_allocate(256);
    if (fun_error_is_error(mem_result.error)) {
        fun_config_destroy(&config);
        return 1;
    }
    char *connection_string = (char *)mem_result.value;
    
    StringTemplateParam params[] = {
        { "host", { .stringValue = host_result.value } },
        { "port", { .intValue = port } },
        { "timeout", { .intValue = timeout } }
    };
    
    fun_string_template(
        "postgresql://${host}:#{port}/main?timeout=#{timeout}",
        params,
        3,
        connection_string,
        256
    );
    
    if (debug) {
        fun_console_write_line("Connecting with: ");
        fun_console_write_line(connection_string);
    }
    
    // Use connection_string...
    
    // Cleanup
    fun_memory_free(&mem_result.value);
    fun_config_destroy(&config);

    return 0;
}
```

---

## See Also

- **[fundamental-string.md](fundamental-string.md)** - String templating
- **[fundamental-console.md](fundamental-console.md)** - Output for errors
- **[fundamental/config/config.h](../../include/fundamental/config/config.h)** - Complete config API
