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

    // Cleanup
    fun_config_destroy(&config);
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
- The INI file is loaded through the handle/stream APIs up to
  `CONFIG_INI_MAX_BYTES` (2 MiB); entries are bounded by `CONFIG_INI_KEY_MAX`
  (256) and `CONFIG_INI_VALUE_MAX` (2048), overlong key/value lines are ignored
  whole, and duplicate keys keep the first value silently. A missing INI file
  yields zero pairs without error.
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
  lookup failures, CLI parse errors, INI open/read failures and allocation
  errors. On failure the `Config` is zeroed and partial state is released.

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
  errors (`ERROR_CODE_CONFIG_ENV_LOOKUP_FAILED`), allocation/hash-map errors
  and `ERROR_CODE_NULL_POINTER` are returned as-is with `value == NULL`
- `fun_config_has()` reports a missing key as `false` with no error, and every
  other lookup error as `false` with that error propagated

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
- The in-memory snapshot is stale after a write: call `fun_config_init()` again
  to observe the new value.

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
