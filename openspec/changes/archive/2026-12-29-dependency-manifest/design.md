# Design

## Context

See `proposal.md` for motivation and `specs/dependency-manifest/spec.md` for required behavior. The CLI is freestanding C17 built with `-nostdlib`, following vendored fundamental conventions: no C stdlib, explicit error enums/results, caller-allocated buffers, shared modules under `src/` without platform branches, and platform-specific code under `arch/`. Build scripts list sources explicitly.

This slice is a shared package library only. It consumes:

- the vendored fundamental config library (`vendor/fundamental/include/fundamental/config/config.h`), whose `Config` resolves `{exe_dir}/fun.ini` for application name `fun`, and which already provides `fun_config_validate_ini`, `fun_config_for_each_ini_line`, `fun_config_set_ini`, and `fun_config_remove_ini`;
- the dependency-specification parser/renderer (`src/package/spec.h`: `fun_dep_spec_parse`, `fun_dep_spec_render`, `fun_dep_spec_error_message`);
- shared package name validation (`fun_package_validate_name` in `src/package/copy.c`/`copy_internal.h`).

Explore spike evidence binding this design (config library behavior confirmed against vendored sources):

- Legacy section headers (`[dependencies]`, `[build]`) are `MALFORMED_LINE` issues in `fun_config_validate_ini`; `fun_config_for_each_ini_line` yields ENTRY records for flat lines, IGNORED records for blank/comment/malformed/overlong lines, and marks later duplicates with `duplicate=true`.
- `fun_config_validate_ini` reports duplicate keys on the later occurrence's line and malformed/empty-key/overlong issues with 1-based line numbers; blank and comment lines are not issues.
- `fun_config_for_each_ini_line` preserves `#sha256=...` and `=` inside values; CRLF comments/values are handled.
- `fun_config_set_ini` replaces only the value token of matching lines (preserving leading indentation, spacing around `=`, trailing spaces/tabs, quoted-value round-trip, mixed line endings, and bytes after NUL); it appends with the dominant line ending, inserts the dominant EOL before an appended line when the file lacks a final newline, and uses LF for an empty file.
- `fun_config_remove_ini` deletes each matching line with its line ending; an unterminated final line loses only its own bytes; a no-match call succeeds with `value=false` as a byte-identical no-op.
- Both writers return `ERROR_CODE_CONFIG_INI_NOT_FOUND` (223) for missing/linked/uncaptured paths and never create `fun.ini`; directory/non-regular targets and write failures return `ERROR_CODE_CONFIG_INI_WRITE_FAILED` (224); malformed keys/values return `ERROR_CODE_CONFIG_PARSE_ERROR` (221). Validation and line scanning treat a missing or directory `fun.ini` as absent success with zero records.
- `fun_config_validate_ini` tracks duplicates via a hash map, so duplicate-key validation is bounded by config limits; `fun_config_init_with_ops` in `vendor/fundamental/src/config/configInternal.h` provides the injectable `get_exe_dir` test seam (spike verified init captures the scratch path with only `ops.get_exe_dir` set). With `-DFUN_INI_TEST_SEAMS`, `fun_config_test_fail_scan_setup/read/close` deterministically force a scanner error (verified `ERROR_CODE_FILE_IO_FAILED`, 19) through `fun_config_validate_ini`/`fun_config_for_each_ini_line`. The target test build flags/includes/sources are recorded in Decision 8; a temp-dir spike compiled and linked the vendored fundamental/spec/copy subset only, leaving the new test/manifest files and the Linux mirror to task 1.3/QA verification.

No changes to vendored fundamental, the spec parser, existing package installers, generators, or commands are made.

## Goals / Non-Goals

**Goals:**
- One config-library-backed manifest module (`src/package/manifest.h/.c`) that reads, validates, classifies, and enumerates flat settings/dependency entries and edits one dependency line at a time with byte-identical untouched content.
- Structured, line-numbered errors for structural issues, names, and specs; stable pairwise-distinct messages and a non-truncating escaped formatter.
- Pure generation of the exact flat initial `fun.ini` template (no section headers, LF endings, canonical dependency lines).
- Deterministic Windows/Linux test suite `tests/manifest/` using the config test seam for scratch manifests.

**Non-Goals:**
- No CLI commands (`add`, `install`, `update`, `remove`, `list`) and no `fun init`/`fun update` rewiring (#7).
- No docs (#8) or full acceptance matrix (#9).
- No vendor directory operations, installer resolution/digest verification, dependency graph/transitive resolution, version ranges, registry, or overlays.
- No changes to existing `fun.ini` readers (build config/generator keep their current behavior), the spec parser, package installers, or vendored fundamental sources.
- No concurrent-edit locking or transactional compare-and-swap between validation and write; the module validates then writes in one process, and config library atomic replacement protects each write.

## Decisions

### 1. Module layout and public API

Files:
- `src/package/manifest.h`: public constants, result enum, diagnostic struct, settings/dependency/entry structs, callbacks, and function declarations.
- `src/package/manifest.c`: shared implementation; no platform branches and no second INI parser/line splitter.
- `tests/manifest/`: `test.c`, `platform.h`, `platform-windows-amd64.c`, `platform-linux-amd64.c`, `build-windows-amd64.bat`, `build-linux-amd64.sh`.

`manifest.h` includes `<stddef.h>`, `fundamental/config/config.h`, `fundamental/string/string.h`, and `package/spec.h`. Public surface (names follow local `fun_` package style; behavior is binding):

```c
#define FUN_MANIFEST_NAME_MAX_BYTES 255
#define FUN_MANIFEST_KEY_MAX CONFIG_INI_KEY_MAX
#define FUN_MANIFEST_VALUE_MAX CONFIG_INI_VALUE_MAX
#define FUN_MANIFEST_SETTING_COUNT 8

typedef enum {
    FUN_MANIFEST_OK = 0,
    FUN_MANIFEST_ERR_NULL_ARGUMENT,
    FUN_MANIFEST_ERR_NOT_FOUND,
    FUN_MANIFEST_ERR_DUPLICATE_KEY,
    FUN_MANIFEST_ERR_MALFORMED_LINE,
    FUN_MANIFEST_ERR_EMPTY_KEY,
    FUN_MANIFEST_ERR_KEY_TOO_LONG,
    FUN_MANIFEST_ERR_VALUE_TOO_LONG,
    FUN_MANIFEST_ERR_LINE_TOO_LONG,
    FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
    FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
    FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
    FUN_MANIFEST_ERR_NAME_IS_SETTING,
    FUN_MANIFEST_ERR_DEPENDENCY_EXISTS,
    FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
    FUN_MANIFEST_ERR_DUPLICATE_NAME,
    FUN_MANIFEST_ERR_INVALID_SETTING_VALUE,
    FUN_MANIFEST_ERR_CONFIG_READ,
    FUN_MANIFEST_ERR_CONFIG_WRITE,
    FUN_MANIFEST_ERR_BUFFER_TOO_SMALL
} FunManifestError;

typedef struct {
    FunManifestError error;       /* OK for a cleared/success diagnostic */
    size_t line;                  /* 1-based line; 0 when not line-specific */
    FunDepSpecError spec_error;   /* OK unless error == INVALID_DEPENDENCY_SPEC */
    int has_key;
    int has_value;
    char key[FUN_MANIFEST_KEY_MAX + 1]; /* raw bytes, NUL-terminated when has_key */
    size_t key_length;                  /* full length; never a truncated copy */
    char value[FUN_MANIFEST_VALUE_MAX + 1]; /* raw bytes, NUL-terminated when has_value */
    size_t value_length;
} FunManifestDiagnostic;

typedef struct {
    String name;
    String version;
    String description;
    String entry;
    String output;
    String standard;
    String flags;
    String cpu;
} FunManifestSettings;

typedef struct {
    String name;      /* NUL-terminated dependency name */
    String spec;      /* NUL-terminated dependency specification text */
} FunManifestDependencySpec;

typedef enum {
    FUN_MANIFEST_ENTRY_SETTING = 0,
    FUN_MANIFEST_ENTRY_DEPENDENCY
} FunManifestEntryKind;

typedef struct {
    FunManifestEntryKind kind;
    size_t line;          /* 1-based physical line number */
    String key;           /* callback-scoped; valid only during the callback */
    String value;         /* callback-scoped; valid only during the callback */
    FunDepSpec spec;      /* dependency only; slices value, callback-scoped; zeroed for settings */
} FunManifestEntry;

typedef void (*FunManifestEntryFn)(const FunManifestEntry *entry, void *context);

int fun_manifest_is_setting(String key);
const char *fun_manifest_setting_key(size_t index); /* documented order; NULL past end */

FunManifestError fun_manifest_read(Config *config, FunManifestEntryFn each,
                                   void *context,
                                   FunManifestDiagnostic *diagnostic);

FunManifestError fun_manifest_add_dependency(Config *config, String name,
                                             String spec,
                                             FunManifestDiagnostic *diagnostic);
FunManifestError fun_manifest_update_dependency(Config *config, String name,
                                                String spec,
                                                FunManifestDiagnostic *diagnostic);
FunManifestError fun_manifest_remove_dependency(Config *config, String name,
                                                FunManifestDiagnostic *diagnostic);

FunManifestError fun_manifest_render(const FunManifestSettings *settings,
                                     const FunManifestDependencySpec *dependencies,
                                     size_t dependency_count,
                                     char *output, size_t output_size,
                                     size_t *output_length,
                                     FunManifestDiagnostic *diagnostic);

const char *fun_manifest_error_message(FunManifestError error);

FunManifestError fun_manifest_format_diagnostic(
    const FunManifestDiagnostic *diagnostic, char *output, size_t output_size,
    size_t *output_length);
```

`String` is `const char *` in `fundamental/string/string.h`; all `String` parameters here are NUL-terminated caller strings. `diagnostic` is optional (may be NULL) on all manifest operations and render; it is cleared at entry and populated on failure. `fun_manifest_error_message` returns static non-empty messages for every enum value including `FUN_MANIFEST_OK`; all messages are pairwise distinct (test iterates every enum value).

Setting keys in documented order: `name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, `cpu`. `fun_manifest_setting_key(index)` returns these in order and NULL for `index >= FUN_MANIFEST_SETTING_COUNT`. `fun_manifest_is_setting` compares exact case-sensitive bytes and returns 0 for NULL/unknown keys.

`fun_manifest_read` has `each == NULL` semantics of validate-only. The entry callback returns `void` so callers cannot stop validation early; `key`, `value`, and `spec` slices are callback-scoped and are not retained after return. `spec` is zero-initialized for settings; for dependencies it is the parse result of `value` and its `source`/`ref` slices point into the callback-scoped value bytes.

`fun_manifest_read` validates the whole manifest before visiting any entry. Internally it runs structural validation, then a classification/validation pass without callbacks, and only when both succeed runs a read-only enumeration pass that re-parses dependency values and invokes `each` in file order. Validation/classification errors return before delivering any callbacks; however, the enumeration pass is itself a third `fun_config_for_each_ini_line` scan, so a scanner error during that pass returns `FUN_MANIFEST_ERR_CONFIG_READ` after any callbacks already delivered for earlier entries (streaming callbacks cannot be retracted). That enumeration-pass scanner error is deterministically injectable with the existing scanner-read seam: `fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED)` (`vendor/fundamental/src/config/config.c` lines 1456-1464) can be armed from inside the manifest visitor callback on the first delivered entry. `config_ini_scan_engine` reads in `CONFIG_INI_CHUNK_SIZE` (4096-byte) chunks (`config.c` line 648, lines 1602-1635), so a valid manifest larger than 4096 bytes (an early valid entry followed by enough accepted comment or blank lines to exceed 4096 bytes, with each line within the 2371-byte line limit) delivers its first callback(s) from chunk 1, the callback arms the read seam, and the next chunk read fails within the same enumeration pass, returning `CONFIG_READ` after the delivered callbacks. The between-passes test hook cannot reach this pass (it fires before classification, not before enumeration); the visitor-callback-armed fixture is required by task 2.2. No entry buffering is added to prevent partial callbacks (Decision 10 rejects buffering entries). Config file changes between passes are out of scope (single-process use).

### 2. Config integration and error mapping

All manifest operations take a caller-initialized `Config *` (expected app name `fun`; the module does not look up paths, resolve executable directories, or construct `fun.ini` paths). Production callers initialize the Config through public `fun_config_init` only; tests use the internal `fun_config_init_with_ops` seam from `vendor/fundamental/src/config/configInternal.h` to inject `get_exe_dir`. Manifest code uses public config APIs only.

- Structural validation: `fun_config_validate_ini` with a visitor that records the first issue and returns false to stop; `result.error` non-OK maps to `FUN_MANIFEST_ERR_CONFIG_READ`. Issue mapping:
  - `DUPLICATE_KEY` -> `FUN_MANIFEST_ERR_DUPLICATE_KEY` (copy issue key; line)
  - `MALFORMED_LINE` -> `FUN_MANIFEST_ERR_MALFORMED_LINE`
  - `EMPTY_KEY` -> `FUN_MANIFEST_ERR_EMPTY_KEY`
  - `KEY_TOO_LONG` -> `FUN_MANIFEST_ERR_KEY_TOO_LONG`
  - `VALUE_TOO_LONG` -> `FUN_MANIFEST_ERR_VALUE_TOO_LONG`
  - `LINE_TOO_LONG` -> `FUN_MANIFEST_ERR_LINE_TOO_LONG`
- Classification/enumeration: `fun_config_for_each_ini_line`. ENTRY records are classified; IGNORED blank/comment records are skipped. Any other ignored reason encountered maps to the same line-numbered codes as above (defensive; structural pass normally catches it first). `result.error` non-OK maps to `CONFIG_READ`. All three scans (structural, classification, and enumeration) use the same config scanner, so a deterministic scanner failure hits the structural pass first; the classification-pass `result.error` -> `CONFIG_READ` mapping is exercised separately by arming a config scanner seam after the structural pass through the test-only between-passes hook compiled under `FUN_INI_TEST_SEAMS` (Decision 8). A scanner failure in the third, enumeration pass maps to `CONFIG_READ` after any callbacks already delivered for earlier entries; it is deterministically injected by arming `fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED)` from the visitor callback on the first delivered entry of a valid manifest larger than the 4096-byte scanner chunk so the next chunk read fails in the same enumeration pass (Decision 1; task 2.2 fixture). The between-passes hook does not reach this pass.
- Edits: `fun_config_set_ini` (add/update) and `fun_config_remove_ini` (remove). Map `ERROR_CODE_CONFIG_INI_NOT_FOUND` to `FUN_MANIFEST_ERR_NOT_FOUND`; `ERROR_CODE_CONFIG_PARSE_ERROR` and any other error maps to `FUN_MANIFEST_ERR_CONFIG_WRITE`. `boolResult.value` false on update (unexpected append) or false on remove after prevalidation (line vanished, no bytes changed) maps to `FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND`/`CONFIG_WRITE` as appropriate: update expecting a match but getting false is `CONFIG_WRITE` (file changed under us), remove getting false is `DEPENDENCY_NOT_FOUND`.
- Post-replacement writer failures: config.h documents that every failure before replacement leaves the target byte-identical, with two distinct post-replacement close paths in addition to the directory sync. (a) A post-replacement directory-sync error (config.h lines 415-420) and a writer **source-close** failure (closing the writer's own source handle: `close_source` in `fun_config_set_ini_with_ops`/`fun_config_remove_ini_with_ops`, config.h lines 474-476, mapped by `fun_ini_writer_map_error` in `vendor/fundamental/src/config/iniWriter.c` lines 108-126 and reported at lines 859-864 for set and 1037-1042 for remove) both return `ERROR_CODE_CONFIG_INI_WRITE_FAILED` (224) with value false. (b) Only the **lazy Config stream handle** close inside `config_ini_invalidate_after_write` (`vendor/fundamental/src/config/config.c` lines 2121-2128, 2142-2146, called from `fun_config_set_ini`/`fun_config_remove_ini` lines 2151-2167; config.h lines 435-441, with config.h line 482 stating remove close failures match set_ini) propagates the close error itself (config.h line 435 says the close failure "carries that close error with value false"), so the close seam `fun_config_test_set_close_failure(..., ERROR_RESULT_FILE_IO_FAILED)` (`vendor/fundamental/src/config/configInternal.h` lines 72-76, `config.c` lines 1395-1409) returns error code 19 (`ERROR_CODE_FILE_IO_FAILED`), not 224, even though the target already holds the complete rewritten/removed result. Only path (b) is exercised by the close seam; both paths are post-replacement and the module's catch-all write-error mapping (any non-`INI_NOT_FOUND` error -> `FUN_MANIFEST_ERR_CONFIG_WRITE`) converts either error to `CONFIG_WRITE` with no rollback, and `fun_config_set_ini` documents that retrying the same write after a sync failure is a successful no-op. Only pre-replacement failures guarantee unchanged bytes. The lazy-handle-close path is deterministically reachable in tests: a public getter (e.g. `fun_config_get_string(&cfg, "name")`) opens the lazy stream, and `fun_config_test_set_close_failure(1 or 2, 1, ERROR_RESULT_FILE_IO_FAILED)` armed under `FUN_INI_TEST_SEAMS` makes `config_ini_close_stream` fail inside `config_ini_invalidate_after_write` after `fun_config_set_ini`/`fun_config_remove_ini` has already replaced the target (mode 1 fails leaving the handle open; mode 2 closes then returns the error); the config write API returns that close error (code 19) and the module maps it to `CONFIG_WRITE`. Add/update/remove tests assert `CONFIG_WRITE`, a line-0 diagnostic, no rollback, and the complete edit result already on disk. The directory-sync and writer source-close failure paths remain documented from config.h with no portable fault seam.
- Missing, linked, and non-regular manifest paths: config validation/scanning treat missing/linked/non-regular paths as zero records success, so `fun_manifest_read` returns OK with zero entries. Config writers never create `fun.ini`. Linked/reparse-point behavior is delegated entirely to the config library (config writers return `ERROR_CODE_CONFIG_INI_NOT_FOUND` for a symbolic-link/reparse-point target per config.h lines 383-387, 470); the module adds no link detection and tests do not create symlinks directly (not deterministic on unprivileged Windows). Add on a missing path reaches `fun_config_set_ini` and maps `ERROR_CODE_CONFIG_INI_NOT_FOUND` to `FUN_MANIFEST_ERR_NOT_FOUND`; add on a directory/non-regular path reaches `fun_config_set_ini` and maps `ERROR_CODE_CONFIG_INI_WRITE_FAILED` to `FUN_MANIFEST_ERR_CONFIG_WRITE` with the target unchanged. Update/remove on a missing, directory, or non-regular path classify the manifest as empty and fail earlier with `FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND`; the writer is never reached for update/remove on those paths. The file is never created.

Config error codes are inspected from `result.error.code` (`ERROR_CODE_CONFIG_INI_NOT_FOUND`) using fundamental error helpers; the module does not depend on lazy Config cache state, since validation uses the independent scanner APIs and successful writes invalidate the lazy stream.

The module keeps all existing config INI bounds (`CONFIG_INI_KEY_MAX` 256, `CONFIG_INI_VALUE_MAX` 2048, `CONFIG_INI_LINE_MAX` 2371 = 256 + 2048 + 1 + 2 + 64) and never truncates; overlong existing lines surface as line-numbered validation errors. Appends and rendered dependency lines are written by the module as `name = value` with a 1..255-byte name and a canonical value <= 2048 bytes, so the raw line is at most 255 + 3 + 2048 = 2306 bytes plus at most a 2-byte line ending (2308 total), below `CONFIG_INI_LINE_MAX` with 63 bytes of headroom. Update, however, preserves existing surrounding formatting through `fun_config_set_ini`, which replaces only the value token without checking the line bound (Decision 5); preserved spacing or trailing padding can push a rewritten line over `CONFIG_INI_LINE_MAX`, which is an explicit out-of-contract bound (Decision 9). In addition, `fun_config_validate_ini` and `fun_config_for_each_ini_line` parse at most `CONFIG_INI_MAX_BYTES` (2 MiB, config.h line 58) total bytes and silently treat bytes beyond the cap as input end (config.c lines 1629-1634), while `fun_config_set_ini`/`fun_config_remove_ini` have no whole-file cap. Read/validation/classification guarantees therefore cover bytes within the 2 MiB cap; manifests larger than the cap are outside the supported contract (later entries are not parsed on read/classification, and edits may match or append beyond the cap). Similarly, config scanners apply NUL-as-EOF semantics (`iniParser.c` line 207; config.h lines 507, 558): the first NUL byte ends read/validation input, while writers preserve bytes after a NUL (config.h lines 367, 465). NUL-containing manifest content is therefore also outside the supported contract (entries at or after the first NUL are not parsed on read/classification, and edits around it follow writer byte preservation). The module adds no local file-size or NUL probe to detect these bounds, keeping all file I/O and parsing in public config APIs.

### 3. Read validation, classification, and precedence

Pipeline for `fun_manifest_read` and internal edit validation:

1. Require `config != NULL`; clear diagnostic. Missing manifest yields zero records.
2. Structural pass via `fun_config_validate_ini`: first issue in file order produces the mapped error with its 1-based line. Duplicate keys include the repeated key copied into the diagnostic; overlong/malformed lines have no key/value. This pass runs before any classification, so structural issues take precedence over dependency value/name errors.
3. Classification pass via `fun_config_for_each_ini_line` over ENTRY records in file order:
   - A known setting key (exact, case-sensitive) is a setting entry; its value is accepted without dependency-spec parsing or name validation.
   - Any other key is a dependency entry. Validate the key first as a dependency name (shared package name rules + flat INI key representability, see Decision 4) using a bounded NUL-terminated copy of the key; failure -> `INVALID_DEPENDENCY_NAME` with line, key, value. Then parse the value with `fun_dep_spec_parse`; any non-OK `FunDepSpecError` -> `INVALID_DEPENDENCY_SPEC` with line, key, value, and `spec_error = parse error`. A value is never silently skipped.
4. Optional enumeration pass (public read with non-NULL `each`): repeat the classification walk, parse dependency values, and invoke `each` in file order with `kind`, `line`, `key`, `value`, and `spec` (zeroed for settings). Any parse failure here is mapped identically (defensive; validation pass already succeeded).

Classifying existing dependencies only validates names/specs; it does not require values to be writable (they already came from a parsed INI file). Setting values are never spec-validated. Empty dependency values fail parsing (`missing scheme`). Comment/blank lines produce no entries.

### 4. Dependency name rules and key representability

A dependency name (existing key on read, requested name on edit, or rendered name) must satisfy both:
- shared package name validation `fun_package_validate_name` (non-NULL `FunPackageCopyError` other than OK -> invalid): valid UTF-8, length 1..255, not `.`/`..`, not starting `.fun-` ASCII case-insensitively, no control bytes, no forbidden path characters (`/ \ : * ? " < > |`), no trailing dot or space, Windows reserved base names rejected; `.hidden` is valid;
- flat INI key representability matching the config writer/parser: non-empty, not starting with `;` or `#`, no `=`, CR, or LF, and no leading or trailing space or tab.

Shared validation already rejects controls/CR/LF; the extra checks reject `=`, leading `;`/`#`, and leading/trailing blanks that the config key dialect cannot store or that would change meaning. Any failure maps to `FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME`. Existing manifest keys parsed by config are already INI-valid keys, so the extra checks mainly protect edits and rendering; both rule sets are still applied.

### 5. Edit semantics and precedence

Requested `name` and `spec` are NUL-terminated caller strings; NULL `name` or `spec` (or NULL config) -> `NULL_ARGUMENT` with no file access. Each edit first validates the whole existing manifest with no name probe:

**Add (`fun_manifest_add_dependency`)**
1. Validate `name` (Decision 4) -> `INVALID_DEPENDENCY_NAME` with key copy.
2. Name equals a known setting -> `NAME_IS_SETTING` (key).
3. Name exists as a dependency in the validated manifest (exact, case-sensitive) -> `DEPENDENCY_EXISTS` (key).
4. Validate/render `spec`: parse with `fun_dep_spec_parse` -> `INVALID_DEPENDENCY_SPEC` (key = requested name, value = requested spec when length <= `CONFIG_INI_VALUE_MAX`, `spec_error`); query required render length via `fun_dep_spec_render`; if canonical length > `CONFIG_INI_VALUE_MAX` -> `VALUE_TOO_LONG` (key = requested name, `has_value` false); render canonically (uppercase digest becomes lowercase); reject canonical value containing CR/LF or leading/trailing space or tab -> `INVALID_DEPENDENCY_VALUE` (key = requested name, `has_value` true with the full canonical rendered value as value). The appended line length is bounded by key <= 255 + ` = ` + value <= 2048 + at most 2-byte line ending = 2308 bytes, below `CONFIG_INI_LINE_MAX` (2371).
5. `fun_config_set_ini(config, name, canonical)`; map errors per Decision 2. Append produces exactly one `name = <canonical>` line through the config writer's dominant-EOL/insert-EOL behavior; success returns `OK`.

**Update (`fun_manifest_update_dependency`)**
1. Validate `name` -> `INVALID_DEPENDENCY_NAME` (requested name as key).
2. Known setting -> `NAME_IS_SETTING` (key).
3. Not an existing dependency -> `DEPENDENCY_NOT_FOUND` (requested name as key).
4. Validate/render `spec` with the same helper/errors as add.
5. `fun_config_set_ini(config, name, canonical)`; config replacing the value token of the single matching line preserves all other bytes; an unexpected `value == false` maps to `CONFIG_WRITE`. Success returns `OK`.

Update does not locally measure or enforce the raw line width (no second parser/line splitter and no vendor change): `fun_config_set_ini` replaces only the value token and preserves leading indentation, spacing around `=`, and trailing spaces/tabs (`vendor/fundamental/src/config/iniWriter.c` lines 648-654) without checking `CONFIG_INI_LINE_MAX` (`config.h` lines 358-362), while the config lexer discards any line whose non-leading-blank content exceeds `CONFIG_INI_LINE_MAX` (more than 2371 non-leading-blank bytes, i.e. 2372 or more, including the CR of CRLF; `iniParser.c` lines 317-322) and reports it as `IGNORED_LINE_TOO_LONG`, which structural validation maps to `LINE_TOO_LONG`. A line with exactly 2371 non-leading-blank bytes is still accepted by the lexer; discard begins at 2372. Update therefore guarantees a structurally valid rewritten line only when the preserved formatting keeps the raw line within `CONFIG_INI_LINE_MAX`; normal formatting is far below the cap (a 255-byte name with ` = `, a 2048-byte canonical value, and CRLF is 2308 bytes, 63 bytes below the limit). A dependency line whose rewritten form exceeds the cap is out-of-contract: for example a 255-byte name with ` = `, a short old value, and 70 trailing spaces is about 329 bytes before the update, but updating it to a 2048-byte canonical spec produces a rewritten line of about 2376 bytes, past `CONFIG_INI_LINE_MAX` 2371. The update still succeeds and replaces only the value token, preserving all padding and other bytes, and the next read structurally rejects the overlong line with a line-numbered `LINE_TOO_LONG`, so the dependency is no longer readable. A normally padded line whose rewritten form stays within the cap updates and re-reads successfully. Task 3.2 tests both cases.

**Remove (`fun_manifest_remove_dependency`)**
1. Validate `name` -> `INVALID_DEPENDENCY_NAME` (requested name as key).
2. Known setting -> `NAME_IS_SETTING` (key).
3. Not an existing dependency -> `DEPENDENCY_NOT_FOUND` (requested name as key; rejected, never a silent no-op).
4. `fun_config_remove_ini(config, name)`; config deletes the line with its line ending; `value == false` maps to `DEPENDENCY_NOT_FOUND` (requested name as key); errors map per Decision 2. Success returns `OK`.

Ordering of 2/3 before spec validation is observable: update/remove of a setting or missing name does not parse the supplied spec; add rejects name conflicts before spec validation. Because the manifest is validated first, any existing manifest error wins over requested-name/spec validation. All validation occurs before the config write. Every pre-replacement failure (validation/name/spec checks, missing or linked path, non-regular target, temporary-file validation/write or replacement failure) leaves the manifest byte-identical. A post-replacement directory-sync, writer source-close, or lazy-handle close failure returns `FUN_MANIFEST_ERR_CONFIG_WRITE` after the target already holds the complete add/update/remove result; the module performs no rollback (config library documents retry-after-sync-failure as a successful no-op). The lazy-handle-close path is deterministically exercised in tests with the lazy-stream close seam (Decision 8); directory sync and writer source-close remain config-documented. Missing-file and linked-path behavior is per Decision 2.

### 6. Initial template renderer

`fun_manifest_render` is pure (no I/O, no Config). Exact output for settings and dependencies is:

```
name = <name>\n
version = <version>\n
description = <description>\n
entry = <entry>\n
output = <output>\n
standard = <standard>\n
flags = <flags>\n
cpu = <cpu>\n
\n
; dependencies\n
<dep0 name> = <canonical dep0 spec>\n
...
```

- Settings are always emitted in that documented order; there is always exactly one blank line after `cpu` and one `; dependencies` comment line; no section headers; all line endings are LF regardless of caller platform; dependency lines follow in input order; zero dependencies ends after the comment line.
- Setting values are emitted as config-dialect `key = value`: verbatim as `key = value`, except a non-empty value of at least two bytes whose first and last bytes are both `"` is wrapped in one extra quote pair (for example `"foo"` renders as `""foo""`), matching `fun_config_set_ini`'s writer rule (config.h lines 374-376) so that config reading strips one outer pair and returns the original value. Canonical dependency specs begin with a scheme name, so that quote-wrap rule never applies to dependency values. Required pointer arguments: `settings != NULL`, all eight `String` fields non-NULL, `output_length != NULL`, `dependency_count == 0 || dependencies != NULL`, and each dependency's `name` and `spec` non-NULL; otherwise `NULL_ARGUMENT`.
- Validation order: required pointers; each setting in documented order (value valid: no CR/LF, no leading/trailing space/tab when non-empty -> `INVALID_SETTING_VALUE`, length > `CONFIG_INI_VALUE_MAX` -> `VALUE_TOO_LONG`; empty values are allowed and render `key = \n`); then each dependency in input order:
  1. validate name (Decision 4) -> `INVALID_DEPENDENCY_NAME`;
  2. known setting name -> `NAME_IS_SETTING`;
  3. duplicate of an earlier rendered dependency name (exact bytes) -> `DUPLICATE_NAME`;
  4. parse/render/validate spec with the same helper as edits -> `INVALID_DEPENDENCY_SPEC`, `VALUE_TOO_LONG`, or `INVALID_DEPENDENCY_VALUE`.
- Renderer diagnostics use generated-file 1-based line numbers for every per-entry validation rejection: setting `i` (0..7) is line `i + 1`; dependency `i` is line `11 + i` (lines 1-8 settings, 9 blank, 10 comment, 11 first dependency). This includes setting value invalid/too-long, dependency invalid name, setting-name collision, duplicate name, invalid spec, and unrepresentable/overlong dependency value; renderer null-argument and buffer-too-small errors use line 0. Diagnostic key/value hold the offending setting key/value, or dependency name with the requested spec (for `INVALID_DEPENDENCY_SPEC`) or canonical rendered value (for `INVALID_DEPENDENCY_VALUE`, which always fits the 2048-byte value bound), when each fits the bounded fields (no truncated copies; an overlong setting value or canonical value sets `has_value = 0` with full `value_length`); `spec_error` is set for parse failures.
- Buffer contract: compute total length; if `output == NULL && output_size > 0` -> `NULL_ARGUMENT` with `*output_length = 0` when non-NULL; on any required-argument or per-entry validation failure write nothing and set `*output_length = 0` when `output_length` is non-NULL; if `output == NULL && output_size == 0` or `output_size < required + 1` -> `BUFFER_TOO_SMALL` with `*output_length = required` (length excluding NUL) and nothing written; on success write bytes plus NUL and set `*output_length = required`. `output == NULL` with `output_size == 0` is the length-query form.
- The renderer does not supply or validate the pinned fundamental line; #7 passes it as a dependency with the canonical `github://nebojsa-simic/fundamental@<tag>#sha256=<digest>` spec.

### 7. Structured diagnostics and formatting

Diagnostic filling:
- Every manifest entry point clears the caller diagnostic at start (`error = OK`, `line = 0`, `spec_error = OK`, `has_key = has_value = 0`, zero length/arrays). Success leaves it cleared.
- On error it sets the error code, line, and copies key/value bytes only when the full length fits with its NUL terminator in the fixed arrays (`<= CONFIG_INI_KEY_MAX` for key, `<= CONFIG_INI_VALUE_MAX` for value; arrays are sized `+ 1`); a 257-byte key or 2049-byte value is therefore not copied and sets `has_key`/`has_value` false while `key_length`/`value_length` hold the full source length. Copies are NUL-terminated; no truncated text is ever present. Presence is distinct from length: a supplied zero-length key or value (for example the empty dependency value from `dep =` on `INVALID_DEPENDENCY_SPEC`, or a requested empty name on `INVALID_DEPENDENCY_NAME`) sets `has_key`/`has_value` true with length 0 and an empty NUL-terminated copy (`key[0]`/`value[0]` is `\0`), so the formatter emits `: key ''`/`: value ''`; only absent/omitted fields leave `has_key`/`has_value` false with length 0. Config structural issues carry key only where the config issue provides it (duplicate key); malformed/empty-key/overlong structural issues carry no key/value. File-derived keys/values fit by config bounds. Line is the 1-based physical manifest line for existing-manifest read/edit errors and the generated-file line for renderer per-entry rejections per Decision 6; line is 0 for edit-request errors, argument, buffer, and config errors. Edit-request diagnostics at line 0 still populate requested-name/spec context: `INVALID_DEPENDENCY_NAME` carries the requested name as key (`has_value` false, `spec_error = OK`); `NAME_IS_SETTING`, `DEPENDENCY_EXISTS`, and `DEPENDENCY_NOT_FOUND` (update/remove of an absent valid name) carry the requested name as key with `has_value` false and `spec_error = OK`; `VALUE_TOO_LONG` carries the requested name as key with `has_value` false and `spec_error = OK`; `INVALID_DEPENDENCY_SPEC` carries the requested name as key, the requested spec as value when it fits, and `spec_error`; `INVALID_DEPENDENCY_VALUE` carries the requested name as key and `has_value` true with the full canonical rendered value as value (canonical length is already <= `CONFIG_INI_VALUE_MAX`), with `spec_error = OK`. Context-free line-0 errors (`NULL_ARGUMENT`, `NOT_FOUND` from add on a missing manifest, `CONFIG_READ`, `CONFIG_WRITE`, `BUFFER_TOO_SMALL`) carry no key, value, or spec error. The formatter omits only the `:<line>` segment when line is 0, and emits the key clause when `has_key` is true and the value clause when `has_value` is true regardless of line.

Error messages (`fun_manifest_error_message`, pairwise distinct including OK):
- OK: "Manifest operation succeeded"
- NULL_ARGUMENT: "Manifest argument is null"
- NOT_FOUND: "Manifest file fun.ini was not found"
- DUPLICATE_KEY: "Manifest contains a duplicate key"
- MALFORMED_LINE: "Manifest contains a malformed line"
- EMPTY_KEY: "Manifest contains a line with an empty key"
- KEY_TOO_LONG: "Manifest key exceeds the configured limit"
- VALUE_TOO_LONG: "Manifest value exceeds the configured limit"
- LINE_TOO_LONG: "Manifest line exceeds the configured limit"
- INVALID_DEPENDENCY_SPEC: "Manifest dependency value is not a valid dependency specification"
- INVALID_DEPENDENCY_VALUE: "Manifest dependency value cannot be stored in fun.ini"
- INVALID_DEPENDENCY_NAME: "Manifest dependency name is invalid"
- NAME_IS_SETTING: "Dependency name conflicts with a known project setting"
- DEPENDENCY_EXISTS: "Dependency already exists in the manifest"
- DEPENDENCY_NOT_FOUND: "Dependency does not exist in the manifest"
- DUPLICATE_NAME: "Manifest input contains a duplicate dependency name"
- INVALID_SETTING_VALUE: "Manifest setting value cannot be stored in fun.ini"
- CONFIG_READ: "Manifest read failed in the configuration library"
- CONFIG_WRITE: "Manifest write failed in the configuration library"
- BUFFER_TOO_SMALL: "Manifest output buffer is too small"

Formatter (`fun_manifest_format_diagnostic`) exact contract:
- NULL `diagnostic` or `output_length`, or `output == NULL` with `output_size > 0` -> `NULL_ARGUMENT`, nothing written; when `output_length` is non-NULL it is set to 0 (including when `diagnostic` is NULL or `output` is NULL with nonzero size; when `output_length` itself is NULL there is nothing to write).
- Output = `fun.ini` + (if `diagnostic->line > 0`: `:<decimal line>`) + `: ` + `fun_manifest_error_message(error)` + optional clauses in this order:
  - if `has_key`: `: key '` + escaped key + `'`
  - if `has_value`: `: value '` + escaped value + `'`
  - if `error == INVALID_DEPENDENCY_SPEC && spec_error != FUN_DEP_SPEC_OK`: `: ` + `fun_dep_spec_error_message(spec_error)`
- Escaping for key/value bytes: ASCII bytes `< 0x20` and `0x7F` become `\xNN` with uppercase hex (4 bytes); all other bytes (including valid UTF-8 `>= 0x80`) are emitted verbatim one byte each. Escaping applies only to key/value content, never to message text.
- Length is computed before writing. `output == NULL && output_size == 0` is a length query returning `BUFFER_TOO_SMALL` with `*output_length = required` (excluding NUL). If `output_size < required + 1`, write nothing, set `*output_length = required`, return `BUFFER_TOO_SMALL` (never truncates). Otherwise write required bytes plus NUL, set `*output_length = required`, and return `OK`. Decimal line numbers are formatted with local digit code (no stdlib). Example: `fun.ini:5: Manifest dependency value is not a valid dependency specification: key 'fundamental': value 'local': Dependency specification is missing a URL scheme`.

### 8. Build and test integration

- Root `build-windows-amd64.bat` and `build-linux-amd64.sh`: add only `src/package/manifest.c` in alphabetical source order; existing CLI build already links config, spec, copy, platform copy backend, and fundamental sources and never defines `FUN_INI_TEST_SEAMS`.
- `tests/manifest/` follows existing suite layout (`test.c`, `platform.h`, `platform-windows-amd64.c`, `platform-linux-amd64.c`, `build-windows-amd64.bat` CRLF batch, `build-linux-amd64.sh` LF executable shell). Shared `test.c` has no `#ifdef`/stdlib and uses platform helpers for scratch directories/files/removal; platform helpers create/cleanup isolated work directories and implement the `get_exe_dir` callback context.
- Tests initialize configs with `fun_config_init_with_ops(&cfg, "fun", 0, NULL, ops)` from `vendor/fundamental/src/config/configInternal.h` (included as `"config/configInternal.h"` with `-I ../../vendor/fundamental/src`), where `ops.get_exe_dir` returns a short scratch directory (within portable `CONFIG_INI_PATH_MAX` including `/fun.ini`), `ops.env_lookup` and `ops.cli_parse` remain zero (unused with app name given and `argc = 0`). Tests read/write scratch files only and never touch repository-root `fun.ini`. Production/root builds compile `manifest.c` without `FUN_INI_TEST_SEAMS`; its production object includes only public config headers and references no config seam headers or symbols.
- Test build scripts compile the test sources and vendored sources with `-DFUN_INI_TEST_SEAMS`; this exposes `fun_config_test_reset_ini_seams`, `fun_config_test_fail_scan_setup/read/close`, and `fun_config_test_set_close_failure` (declared in `configInternal.h` lines 39-84, 72-76) so tests deterministically force scanner errors (`ERROR_RESULT_FILE_IO_FAILED`, code 19) for `CONFIG_READ` mapping, including arming the read seam from the visitor callback for the enumeration-pass error (Decisions 1/2), and lazy-handle close errors (`config_ini_close_stream`, `config.c` lines 1391-1414) for post-replacement `CONFIG_WRITE` mapping; tests reset seams between cases. The seam counters fail the first N armed scanner calls (decrementing on each failure), so `fail_count` 1 fails the structural pass; because the structural and classification passes use the same scanner, a classification-pass failure cannot be armed from outside before the call. Under `FUN_INI_TEST_SEAMS` only, `manifest.c` calls a test-provided `void fun_manifest_test_between_passes(void)` after the structural pass succeeds and before the classification pass; `test.c` defines it to arm `fun_config_test_fail_scan_setup/read/close(1, ...)` when a test requests classification-pass failure. Production builds never define the macro, so the hook call and symbol are compiled out and production `manifest.c` references no seam symbols. No vendor files are edited and production builds never define the seam.
- Target Windows test build (relative to `tests/manifest/`): flags `gcc --std=c17 -Os -nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables -DFUN_INI_TEST_SEAMS -e mainCRTStartup -mconsole`, includes `-I . -I ../../src -I ../../include -I ../../vendor/fundamental/include -I ../../vendor/fundamental/src`, link `-lkernel32 -lws2_32 -ladvapi32 -o test.exe`, and sources:
  - not yet written and not proven by the spike; task 1.3 verifies these compile/link in the target: `test.c` (created in task 1.1 with the task 1.1 assertions and extended in task 1.3 with fixture helpers), `platform-windows-amd64.c` (task 1.3), `../../src/package/manifest.c` (task 1.1)
  - spike-proven subset (compiled and linked in a temp-dir probe with its own entry point, `fun_config_init_with_ops`, seam scan faults, and `fun_package_validate_name`): `../../src/package/spec.c`, `../../src/package/copy.c`, `../../arch/package/windows-amd64/copy.c`
  - spike-proven vendored startup source: `../../vendor/fundamental/arch/startup/windows-amd64/windows.c`
  - spike-proven vendored fundamental sources: `../../vendor/fundamental/src/async/async.c`, `../../vendor/fundamental/src/config/cliParser.c`, `../../vendor/fundamental/src/config/config.c`, `../../vendor/fundamental/src/config/iniParser.c`, `../../vendor/fundamental/src/config/iniWriter.c`, `../../vendor/fundamental/src/console/console.c`, `../../vendor/fundamental/src/filesystem/directory.c`, `../../vendor/fundamental/src/filesystem/file_create.c`, `../../vendor/fundamental/src/filesystem/file_exists.c`, `../../vendor/fundamental/src/filesystem/file_size.c`, `../../vendor/fundamental/src/filesystem/path.c`, `../../vendor/fundamental/src/hashmap/hashmap.c`, `../../vendor/fundamental/src/platform/platform.c`, `../../vendor/fundamental/src/string/stringConversion.c`, `../../vendor/fundamental/src/string/stringOperations.c`, `../../vendor/fundamental/src/string/stringValidation.c`, `../../vendor/fundamental/src/stream/streamFromFile.c`, `../../vendor/fundamental/src/stream/streamRead.c`
  - spike-proven vendored fundamental arch sources: `../../vendor/fundamental/arch/async/windows-amd64/async.c`, `../../vendor/fundamental/arch/config/windows-amd64/env.c`, `../../vendor/fundamental/arch/config/windows-amd64/iniReplace.c`, `../../vendor/fundamental/arch/console/windows-amd64/console.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileHandle.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileRead.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileReadMmap.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileReadRing.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileWrite.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileWriteMmap.c`, `../../vendor/fundamental/arch/file/windows-amd64/fileWriteRing.c`, `../../vendor/fundamental/arch/filesystem/windows-amd64/directory.c`, `../../vendor/fundamental/arch/filesystem/windows-amd64/file_create.c`, `../../vendor/fundamental/arch/filesystem/windows-amd64/file_exists.c`, `../../vendor/fundamental/arch/filesystem/windows-amd64/file_size.c`, `../../vendor/fundamental/arch/filesystem/windows-amd64/path.c`, `../../vendor/fundamental/arch/memory/windows-amd64/memory.c`, `../../vendor/fundamental/arch/platform/windows-amd64/platform.c`, `../../vendor/fundamental/arch/sync/windows-amd64/sync.c`
- Target Linux test build (mirrored module set, not built or verified in explore; left to task 1.3/QA verification): uses the same module set with `platform-linux-amd64.c` (defines `main`; no startup source), `test.c`, `../../src/package/manifest.c`, and `../../arch/package/linux-amd64/copy.c`, with the same `../../vendor/fundamental/src/...` list plus `../../vendor/fundamental/arch/async/linux-amd64/async.c`, `../../vendor/fundamental/arch/config/linux-amd64/env.c`, `../../vendor/fundamental/arch/config/linux-amd64/iniReplace.c`, `../../vendor/fundamental/arch/console/linux-amd64/console.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileHandle.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileRead.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileReadMmap.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileReadRing.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileWrite.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileWriteMmap.c`, `../../vendor/fundamental/arch/file/linux-amd64/fileWriteRing.c`, `../../vendor/fundamental/arch/filesystem/linux-amd64/directory.c`, `../../vendor/fundamental/arch/filesystem/linux-amd64/file_create.c`, `../../vendor/fundamental/arch/filesystem/linux-amd64/file_exists.c`, `../../vendor/fundamental/arch/filesystem/linux-amd64/file_size.c`, `../../vendor/fundamental/arch/filesystem/linux-amd64/path.c`, `../../vendor/fundamental/arch/memory/linux-amd64/memory.c`, `../../vendor/fundamental/arch/platform/linux-amd64/platform.c`, `../../vendor/fundamental/arch/sync/linux-amd64/sync.c`; flags `gcc --std=c17 -Os -DFUN_INI_TEST_SEAMS` with the same five `-I` directories (`.`, `../../src`, `../../include`, `../../vendor/fundamental/include`, `../../vendor/fundamental/src`) and `-o test`.
- Directory/missing/linked target behavior: missing and directory `fun.ini` validate/scan as zero records success (spike-verified); add on missing maps writer 223 to `NOT_FOUND`; add on directory maps writer 224 to `CONFIG_WRITE` with target unchanged (spike-verified, the deterministic public-API pre-replacement `CONFIG_WRITE` exercise); update/remove on missing or directory fail prevalidation with `DEPENDENCY_NOT_FOUND` and never call the writer. Update/remove writer errors map per the shared mapping code. Post-replacement lazy-handle close failures are deterministically exercised for add, update, and remove: open the lazy stream with a public getter for an existing key (e.g. `fun_config_get_string(&cfg, "name")` on a manifest with `name` on line 1), arm `fun_config_test_set_close_failure(1 or 2, 1, ERROR_RESULT_FILE_IO_FAILED)` (covering mode 1 fail-leaving-open and mode 2 fail-after-close), apply the valid edit, and assert `CONFIG_WRITE`, a line-0 diagnostic, no rollback, and the target already holding the complete appended/updated/removed result; reset config seams between cases. The directory-sync and writer source-close post-replacement failure paths have no portable fault seam and remain config-documented. Linked/reparse-point paths are delegated to the config library (absent on read, `ERROR_CODE_CONFIG_INI_NOT_FOUND` on write) and are not directly tested because symlink creation is not deterministic on unprivileged Windows.
- Test coverage is grouped with its implementation: config seam read/edit fixtures; structural/name/spec diagnostics; forced scanner-error mapping to `CONFIG_READ` for structural, classification (test-only between-passes hook), and enumeration passes (visitor-callback-armed read seam on a valid manifest larger than the 4096-byte chunk, asserting `CONFIG_READ` after already-delivered callbacks); read enumeration, validate-only NULL visitor, NULL Config/argument checks, missing/non-regular manifest; add/update/remove byte-identity on LF and CRLF, formatting preservation, update whose rewritten line exceeds the cap out-of-contract behavior (for example the ~329-byte padded line updated to a 2048-byte value becoming ~2376 bytes; only value token changes, next read rejects line-numbered `LINE_TOO_LONG`) and normal within-cap padded update re-read, valid 1-byte/255-byte/`.hidden`/`my-lib` names across read, add, update, remove, and render tests and invalid-name rejection including `.fun-`/`.Fun-` and reserved Windows base names on reads, edits, and rendering, canonical digest normalization, combined precedence assertions, all rejection/atomic-failure/directory-target cases, line-cap boundary acceptance at 2371 non-leading bytes and rejection at 2372, and post-replacement lazy-handle close-failure seam for add/update/remove (`CONFIG_WRITE`, line 0, no rollback, complete edit result on disk); mixed-fixture file-order enumeration; exact template bytes, empty and quote-wrapped setting values, setting/dependency value rejection (including parseable-but-unrepresentable `file:///opt/lib ` canonical value diagnostics and a renderer dependency whose valid canonical spec exceeds 2048 bytes rejected with `VALUE_TOO_LONG` at line `11 + i` with `has_key` true, `has_value` false with full `value_length`, OK `spec_error`, and `*output_length` reset 0), renderer validation with `*output_length` reset, buffer contract; message distinctness, diagnostic population/entry clearing (including stale fields on a later context-free failure)/success clearing, line-0 edit-request context (`DEPENDENCY_NOT_FOUND` carrying the requested name as key; `INVALID_DEPENDENCY_VALUE` carrying canonical value; `INVALID_DEPENDENCY_SPEC` carrying requested value and `spec_error`; `NULL_ARGUMENT` and missing-manifest add `NOT_FOUND` context-free), present zero-length value diagnostics (`dep =` with `has_value` true and `: value ''`), diagnostic copy boundaries (256/2048 fit; 257-byte key and 2049-byte value set false with full lengths), NULL diagnostic across all operations/render, formatter line/escaping/clause-order/line-0-context/length query/NULL-argument `*output_length` reset; linked-path behavior delegated to the config library without symlink tests; source hygiene check (no second INI parser/line splitter/path lookup, no local size/NUL probe, no vendor edits).

### 9. Risks / Trade-offs

- **Two/three config scans per read**: structural pass, classification pass, and optional enumeration pass read the manifest multiple times via independent config scanners. This guarantees structural errors precede classification and no entries are emitted for invalid manifests; manifests are small and this avoids buffering entries. Concurrent external modification between passes is not guarded (single-process CLI model) -> mitigation: documented non-goal; writes are atomic per config writer. A scanner failure during the third, enumeration pass returns `CONFIG_READ` after any callbacks already delivered for earlier entries (validation/classification errors return before any callbacks); it is deterministically injected by arming `fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED)` from the visitor callback on the first delivered entry of a valid manifest larger than the 4096-byte scanner chunk so the next chunk read fails in the same pass (the between-passes hook cannot reach it), and entries are not buffered to suppress partial callbacks.
- **Config INI bounds**: keys > 256 bytes, values > 2048 bytes, or lines exceeding `CONFIG_INI_LINE_MAX` (2371 non-leading-blank bytes; discard starts at 2372) are rejected line-numbered by structural validation and never truncated; edit/render prevalidation rejects canonical specs > 2048 bytes (`VALUE_TOO_LONG`) and names > 255 bytes (`INVALID_DEPENDENCY_NAME`). Add and render keep raw lines within 2308 bytes including CRLF, but update preserves existing formatting and can exceed the cap: `fun_config_set_ini` rewrites only the value token without enforcing `CONFIG_INI_LINE_MAX`, and the module adds no local raw-line-width scanner or vendor change. Update guarantees a readable line only when preserved formatting keeps the raw line within the limit; lines whose rewritten form exceeds the cap (for example a 255-byte name with ` = `, a short old value, and 70 trailing spaces—~329 bytes as stored—updated to a 2048-byte canonical spec, giving a ~2376-byte rewritten line) are out-of-contract (update succeeds, only the value token changes, next read rejects the line-numbered `LINE_TOO_LONG`). In addition, config scanners parse at most `CONFIG_INI_MAX_BYTES` (2 MiB) total bytes and silently end input at the cap while writers have no whole-file cap; manifests over 2 MiB are outside the supported contract (later entries are not parsed on read/classification and edits may match or append beyond the cap). Likewise config scanners treat the first NUL byte as end of input (NUL-as-EOF) while writers preserve bytes after a NUL, so NUL-containing manifests are also outside the supported contract (entries at or after the first NUL are not parsed on read/classification). The module adds no local size or NUL probe.
- **Post-replacement writer failure window**: pre-replacement failures leave the manifest byte-identical, but config.h documents post-replacement directory-sync and writer source-close failures as `ERROR_CODE_CONFIG_INI_WRITE_FAILED` (224) and lazy Config stream handle-close failures as carrying the close error itself (19 via the seam); the manifest module maps either kind as `CONFIG_WRITE` after the target already holds the complete edit result and does not roll back (config documents retry-after-sync-failure as a no-op). The lazy-handle close path is tested deterministically via `fun_config_test_set_close_failure`; the directory-sync and writer source-close paths remain config-documented.
- **Linked manifest paths**: linked/reparse-point behavior is delegated to the config library (absent on read, `ERROR_CODE_CONFIG_INI_NOT_FOUND` on write) and is not directly tested because symlink creation is not deterministic on unprivileged Windows.
- **Legacy sectioned manifest error points at the header line**: `[dependencies]`/`[build]` are structural malformed-line errors at the section header line before the legacy `local` value line; minimal legacy-value fixtures report the value's own line. Both are line-numbered errors per acceptance.
- **Windows config path rendering quirk**: existing library behavior strips drive prefixes in `Config.ini_path_buf`; root-relative paths still work with Windows file APIs and this slice does not change it. Tests keep scratch paths short and use the config seam.
- **Key representability beyond shared name rules**: shared package name validation permits bytes such as `=` or leading `;`/`#` that a flat INI key cannot store; the manifest adds INI-key checks so edits/render cannot produce unreachable or malformed lines, while `.hidden` and Unicode package names remain valid.
- **Empty and quoted setting values**: renderer emits `key = \n` for empty setting values (valid flat INI, round-trips as empty) and wraps non-empty values >= 2 bytes starting/ending with `"` in one extra quote pair like the config writer so config reading returns the original bytes; canonical dependency specs begin with a scheme name so the wrap rule never applies to them.
- **No CLI wiring**: module is unexposed until #7; no smoke-test impact now (no init template behavior changed in this slice).

### 10. Alternatives considered

- **Writing a local INI scanner/writer** (rejected by AGENTS.md and issue #3 constraint: all reads/writes must go through the fundamental config library so build and dependency code cannot disagree).
- **Parsing lines via `fun_config_for_each_ini`/getters** (loses 1-based line numbers, ignored/malformed line reporting, and duplicate visibility; rejected in favor of `validate_ini` + `for_each_ini_line`).
- **Accepting legacy sectioned/locale formats or bare `local`** (rejected: issue acceptance requires line-numbered rejection; no silent skip).
- **Fixed arrays of manifest entries returned to callers** (would impose an arbitrary manifest capacity and copying; callback enumeration with callback-scoped slices matches existing config scanner style). Callback is `void`-returning to ensure whole-manifest validation cannot be cut short.
- **Returning pointers into config scanner storage in diagnostics** (dangling after callback; rejected in favor of bounded copies with `has_key`/`has_value` and no truncation).
- **Editing by rewriting whole file or local line edits** (would break byte-identical untouched content/CRLF preservation and duplicate AGENTS.md rules; rejected in favor of `fun_config_set_ini`/`fun_config_remove_ini`).
- **Creating `fun.ini` on edit from an empty template** (rejected per settled explore: edits never create the manifest; config writer itself never creates files; add on a missing path maps to `NOT_FOUND`, while update/remove fail prevalidation with `DEPENDENCY_NOT_FOUND`).
- **Renderer writing generated content to disk** (rejected: pure renderer returning bytes; #7 owns writing/pinning the fundamental line).
- **Silent no-op remove for missing dependency** (config library returns `value=false` no-op, but manifest requires explicit dependency-not-found rejection so callers never misreport removal).
- **Locally measuring raw line width to reject over-padded updates** (rejected: it would require a second local line scanner/parser outside the config library, and the vendored config API exposes no raw-line-width result; update instead documents the explicit out-of-contract bound where preserved padding pushes a rewritten line over `CONFIG_INI_LINE_MAX`, with the writer still replacing only the value token and the next read rejecting the line-numbered `LINE_TOO_LONG`).
