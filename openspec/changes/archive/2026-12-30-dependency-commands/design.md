# Design

## Context

See `proposal.md` for motivation and the capability specs for required behavior. The CLI is freestanding C17 (`-nostdlib`, no C stdlib), uses caller-allocated/bounded buffers and fundamental memory/config/string/file/console/crypto APIs, keeps platform-specific code under `arch/`, and lists sources explicitly in build scripts.

Existing building blocks on main:

- `src/package/spec.{h,c}`: `fun_dep_spec_parse`, `fun_dep_spec_render`, `fun_dep_spec_default_name`, error messages. Slices in `FunDepSpec` point into the caller's input buffer.
- `src/package/manifest.{h,c}`: config-library-backed `fun_manifest_read` (visitor, validate-only with NULL visitor), `fun_manifest_add_dependency`, `fun_manifest_update_dependency`, `fun_manifest_remove_dependency`, `fun_manifest_render`, `fun_manifest_format_diagnostic`, `fun_manifest_is_setting`.
- `src/package/copy_internal.h`: `FunPackageOps`, `fun_package_default_ops`, `fun_package_entry_kind`, `fun_package_validate_name`, `fun_package_compose_child`, `fun_package_validate_path`; shared installers `fun_package_install_{github,git,file}_at` with explicit vendor root and injected ops; public wrappers default to `vendor`. The ops table is extended with raw-path marker file read/write operations (section 1/2) implemented in both platform copy backends.
- `src/package/github.{h,c}`: `FunPackageGithubResult` currently reports only `resolved_tag`; it already computes `fun_crypto_sha256` over the downloaded archive when a digest is supplied and discards it otherwise. `src/package/github_internal.h` declares `fun_package_install_github_at` and `fun_package_github_default_ops`/limits used by the default install adapter.
- `src/package/git.{h,c}`: result reports lowercase 40-hex `resolved_commit`. `src/package/git_internal.h` declares `fun_package_install_git_at` and `fun_package_git_default_ops`/limits used by the default install adapter.
- `src/commands/cmd_init.c`: scaffold plus legacy sectioned `T_INI` template and `fun_vendor_fundamental()` call; `cmd_update.c` calls `fun_vendor_fundamental()`.
- `src/main.c`: registers 8 commands (limit 16). `build-windows-amd64.bat` and `build-linux-amd64.sh` list sources explicitly.
- Tests: `tests/manifest` and `tests/github-dependency-archive` compile explicit source lists with platform helper files and `-DFUN_INI_TEST_SEAMS` where config seams are needed.

## Goals / Non-Goals

**Goals:**

- Thin CLI command wrappers over one shared, deterministically testable orchestration module.
- Exact, documented stdout/stderr/exit behavior and marker semantics.
- Verification/install before marker write before manifest edit everywhere.
- Unbounded dependency iteration using fundamental `Array`/memory APIs, with no fixed caps or truncation.
- Deterministic tests with injected installer ops plus offline file-only CLI command tests.

**Non-Goals:**

- No changes to `build` scanner/generator behavior or existing build specs; only prove/build-test manifest immutability.
- No changes to copy/install algorithm behavior beyond extending the shared `FunPackageOps` table and both existing `arch/package/<os>` copy backends with raw-path marker file read/write operations; dependency/marker modules consume `FunPackageOps`/internal helpers, and no new platform files or platform branches in shared modules are added.
- No new INI/JSON parser, no libc shims, no platform branches in shared modules.
- No GitHub CLI test requiring network; no docs update (#8) or full acceptance matrix (#9).
- No `vendor/fundamental/VERSION` file from the new init/update path; `.fun-installed` is the state record. Existing `src/fun/vendor.c` may remain compiled but is no longer called by `init`/`update`.

## Decisions

### 1. Module layout and APIs

**Modified files**

- `src/package/copy_internal.h`: extend `FunPackageOps` with raw-path marker file operations (implemented by `fun_package_arch_write_marker_file` and `fun_package_arch_read_marker_file` in both `arch/package/windows-amd64/copy.c` and `arch/package/linux-amd64/copy.c`, wired into `fun_package_default_ops()`):
  ```c
  typedef enum {
      FUN_PACKAGE_MARKER_READ_OK = 0,        /* regular file, bytes read <= capacity */
      FUN_PACKAGE_MARKER_READ_MISSING,       /* path absent */
      FUN_PACKAGE_MARKER_READ_TOO_LARGE,     /* regular file size > capacity */
      FUN_PACKAGE_MARKER_READ_UNREADABLE     /* link/reparse/non-regular/open/read error */
  } FunPackageMarkerReadStatus;

  typedef struct FunPackageOps {
      /* ... existing fields unchanged ... */
      FunPackageCopyError (*write_marker_file)(
          const char *path, size_t path_length,
          const char *bytes, size_t bytes_length);
      FunPackageCopyError (*read_marker_file)(
          const char *path, size_t path_length,
          char *buffer, size_t capacity, size_t *length,
          FunPackageMarkerReadStatus *status);
  } FunPackageOps;
  ```
  Semantics:
  - Both operations take an already-composed raw path slice and never perform path lookup/normalization in shared code; backends reuse their raw-path handling so long Windows paths work through existing extended-length conversion (`win_prepare_extended` in `arch/package/windows-amd64/copy.c`) and Linux raw-path syscalls (no fundamental `fun_file_*` path limit). Both reject embedded NUL/invalid path bytes with existing `INVALID_PATH`/`PATH_TOO_LONG`/`INVALID_DESTINATION` semantics.
  - `write_marker_file`: create the regular file when absent or truncate an existing regular file to exactly `bytes_length` bytes, writing all bytes at offset 0 and closing; must not follow a final symlink/reparse point or accept a directory/non-regular target (reject with `FUN_PACKAGE_COPY_ERR_INVALID_DESTINATION` or `IO` without modifying the link/other target); no parent directories are created; returns `OK`, `INVALID_PATH`, `PATH_TOO_LONG`, `INVALID_DESTINATION`, `IO`, or `OUT_OF_MEMORY`. Windows uses extended-length `CreateFileW` with reparse-point refusal (`FILE_FLAG_OPEN_REPARSE_POINT`/attribute check) and write loop; Linux opens raw path with `O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW`, verifies `fstat` regular file, writes all bytes and closes.
  - `read_marker_file`: callers pass `capacity` > 0 (marker check passes `FUN_PACKAGE_MARKER_MAX_BYTES` = 2048); open an existing regular file read-only without following a final symlink/reparse point; if absent -> `OK` with `*status = MISSING`, `*length = 0`; if link/reparse/non-regular/open/read/size error -> `OK` with `*status = UNREADABLE`; if a regular file is larger than `capacity` -> `OK` with `*status = TOO_LARGE`; otherwise read up to `capacity` bytes and return `OK` with `*status = OK`, `*length` set. Only path argument/allocation errors return a `FunPackageCopyError` (never report link/unreadable/oversized markers as fatal command errors). Windows uses extended-length path + reparse refusal; Linux uses `O_RDONLY|O_NOFOLLOW`, `fstat` regular check and bounded read loop.
  - `fun_package_default_ops()` wires the two `fun_package_arch_*` functions; tests copy the default ops table and may override either function pointer to inject IO/too-large/unreadable/missing outcomes deterministically.
- `src/package/github.h`: extend `FunPackageGithubResult`:
  ```c
  typedef struct {
      char resolved_tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
      char archive_sha256[65]; /* lowercase 64 hex on success; empty on failure */
  } FunPackageGithubResult;
  ```
- `src/package/github.c`: at entry of `fun_package_install_github_at`, clear both `resolved_tag[0]` and `archive_sha256[0]` when result is non-NULL. After compressed fetch/cap/status checks, always compute `fun_crypto_sha256` over the archive bytes and format lowercase hex; if the spec has a digest, compare expected bytes against the same computed hash as today. Keep the computed hex buffer until after successful swap, then copy it into `result->archive_sha256` (and copy `resolved_tag` as today). Any failure leaves both fields empty (including commit refs where tag is empty but digest is populated on success).
- `src/package/manifest.h/.c`: expose two helpers reusing existing static validation logic without adding a parser:
  ```c
  FunManifestError fun_manifest_validate_name(String name);
  FunManifestError fun_manifest_precheck_add(Config *config, String name,
                                             String spec,
                                             FunManifestDiagnostic *diagnostic);
  ```
  `fun_manifest_validate_name` validates shared package-name rules plus flat INI key representability; NULL -> `NULL_ARGUMENT`, invalid -> `INVALID_DEPENDENCY_NAME`, valid -> `OK`, no I/O. `fun_manifest_precheck_add` runs the same validation sequence as `fun_manifest_add_dependency` (existing manifest validation, requested name, setting conflict, duplicate dependency, spec parse/canonical render/storability/limits) and then performs a read-only target check on the manifest location resolved by Config, without any writer call. Diagnostic semantics match add; it leaves `fun.ini` byte-identical and creates nothing.

  Target-check mechanism (feasible with current public APIs, no new path lookup rule): Config initialization captures the resolved path in the public `Config.ini_path_valid`/`Config.ini_path_buf` fields (the same `{exe_dir}/fun.ini` location the config library uses). After the add validation sequence, precheck probes that location read-only with the existing reparse-aware `fun_package_entry_kind(fun_package_default_ops(), config->ini_path_buf, length, &kind)` helper from `package/copy_internal.h` (already included by `manifest.c`), matching config writer behavior as closely as possible:
  - `!config->ini_path_valid` or empty `ini_path_buf` -> `NOT_FOUND` line-0 diagnostic (config writer reports uncaptured path as not found);
  - `kind == FUN_PACKAGE_ENTRY_MISSING` or `kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE` -> `NOT_FOUND` line-0 diagnostic (writer refuses missing and linked targets as not found);
  - `kind == FUN_PACKAGE_ENTRY_REGULAR_FILE` -> success (prior validations passed);
  - `kind == FUN_PACKAGE_ENTRY_DIRECTORY` or `FUN_PACKAGE_ENTRY_OTHER`, or a probe error -> `CONFIG_WRITE` line-0 diagnostic (config writer maps non-regular targets/write failures to write failure; read validation already treated them as empty).
  The probe runs after manifest/name/setting/duplicate/spec validation so error precedence matches add (for example invalid spec on a missing path returns the spec error, not `NOT_FOUND`). Missing and linked manifests already read as empty valid manifests, so validation proceeds normally before the probe. Feasibility is testable with the existing `fun_config_init_with_ops` `get_exe_dir` scratch seam plus the platform link/junction helper added to `tests/manifest/platform.h/.c` (section 8: capability-aware directory link copied from the `tests/git-dependency` pattern); no writer or temporary file is involved.

**New files**

- `src/package/marker.{h,c}` — installed-state marker (section 2):
  ```c
  #define FUN_PACKAGE_MARKER_FILENAME ".fun-installed"
  #define FUN_PACKAGE_MARKER_MAX_BYTES 2048 /* == CONFIG_INI_VALUE_MAX */

  typedef enum {
      FUN_PACKAGE_MARKER_OK = 0,
      FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT,
      FUN_PACKAGE_MARKER_ERR_INVALID_NAME,
      FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
      FUN_PACKAGE_MARKER_ERR_INVALID_PATH,
      FUN_PACKAGE_MARKER_ERR_PATH_TOO_LONG,
      FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED,
      FUN_PACKAGE_MARKER_ERR_IO,
      FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY
  } FunPackageMarkerError;

  typedef enum {
      FUN_PACKAGE_INSTALL_STATE_INSTALLED = 0,
      FUN_PACKAGE_INSTALL_STATE_MISSING,
      FUN_PACKAGE_INSTALL_STATE_MISMATCH
  } FunPackageInstallState;

  FunPackageMarkerError fun_package_marker_write(
      const FunPackageOps *fs_ops, const char *vendor, size_t vendor_length,
      const char *name, const char *canonical_spec, size_t spec_length);
  FunPackageMarkerError fun_package_marker_check(
      const FunPackageOps *fs_ops, const char *vendor, size_t vendor_length,
      const char *name, const char *canonical_spec, size_t spec_length,
      FunPackageInstallState *state);
  const char *fun_package_marker_error_message(FunPackageMarkerError error);
  ```
- `src/package/dependency.{h,c}` — command orchestration and installer seam:
  ```c
  typedef void (*FunDependencyWriteFn)(const char *line, void *context);

  typedef struct {
      char resolved_tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
      char archive_sha256[65];
      char resolved_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
  } FunDependencyPin;

  typedef enum {
      FUN_DEPENDENCY_INSTALL_OK = 0,
      FUN_DEPENDENCY_INSTALL_ERR_GITHUB,
      FUN_DEPENDENCY_INSTALL_ERR_GIT,
      FUN_DEPENDENCY_INSTALL_ERR_FILE
  } FunDependencyInstallStatus;

  typedef struct {
      FunDependencyInstallStatus status;
      FunPackageGithubError github_error;
      FunPackageGitError git_error;
      FunPackageCopyError file_error;
      FunDependencyPin pin;
  } FunDependencyInstallOutcome;

  typedef struct {
      FunDependencyInstallOutcome (*install)(
          const FunDepSpec *spec, const char *name, const char *vendor,
          size_t vendor_length, const FunPackageOps *fs_ops, void *context);
      FunDependencyWriteFn write_stdout; /* complete line, without newline */
      FunDependencyWriteFn write_stderr; /* complete line, without newline */
      const FunPackageOps *fs_ops;
      const char *vendor;
      size_t vendor_length;
      void *context;
  } FunDependencyOps;

  const FunDependencyOps *fun_dependency_default_ops(void);

  int fun_dependency_add(Config *config, int argc, const char **argv,
                         const FunDependencyOps *ops);
  int fun_dependency_install(Config *config, int argc, const char **argv,
                             const FunDependencyOps *ops);
  int fun_dependency_remove(Config *config, int argc, const char **argv,
                            const FunDependencyOps *ops);
  int fun_dependency_list(Config *config, int argc, const char **argv,
                          const FunDependencyOps *ops);
  int fun_dependency_update(Config *config, int argc, const char **argv,
                            const FunDependencyOps *ops);

  void fun_dependency_init_settings(const char *cpu,
                                    FunManifestSettings *settings);
  int fun_dependency_init_project(Config *config,
                                  const FunDependencyOps *ops,
                                  const FunManifestSettings *settings);
  ```
  `argv` is the CLI form received by `cmd_*_execute`: `argv[0]` is the command name. Shared entry points return 0 or 1 and emit all output through `ops->write_stdout`/`write_stderr`. Production default ops (`fun_dependency_default_ops`) use vendor root `"vendor"`, `fun_package_default_ops()`, console line sinks, and an install adapter switching on `spec->transport`: GitHub -> `fun_package_install_github_at(spec, name, &r, vendor, vendor_length, fun_package_github_default_ops(), fs_ops, NULL)` copying `resolved_tag` + `archive_sha256`; git -> `fun_package_install_git_at(...)` copying `resolved_commit`; file -> `fun_package_install_file_at(spec, name, vendor, vendor_length, fs_ops)`. `dependency.c` includes `package/copy_internal.h`, `package/github_internal.h`, and `package/git_internal.h` for those `_at`/default-ops declarations (public `github.h`/`git.h` alone do not declare them). Tests copy the default ops table, replace `install`, sinks, `context`, and `vendor` root. `fun_dependency_init_settings` fills the fixed scaffold settings with `cpu` (the caller supplies the validated configured/default CPU string). `fun_dependency_init_project` is the testable `cmd_init` dependency/manifest stage: it reads the manifest path from the caller's Config (`ini_path_valid`/`ini_path_buf`), performs fundamental install -> pinned spec -> marker -> render -> manifest write (section 6), and is called by `cmd_init_execute` after scaffolding; tests call it directly with a scratch Config and injected ops.
- Thin command files:
  - `src/commands/cmd_add.{h,c}`: open Config via `fun_config_init(&cfg, "fun", argc, argv)` (destroy after); call `fun_dependency_add(&cfg, argc, argv, fun_dependency_default_ops())`. Same pattern for `cmd_install`, `cmd_remove`, `cmd_list`, `cmd_update`.
  - `cmd_init.c` reworked and given an injectable entry in `cmd_init.h`:
    ```c
    int cmd_init_execute_with_config(Config *config,
                                     const FunDependencyOps *ops);
    ```
    `cmd_init_execute` initializes `Config` for app `fun` from `argc`/`argv`, calls `cmd_init_execute_with_config(&cfg, fun_dependency_default_ops())`, then destroys `Config`. The seam keeps Config open for CPU and manifest path, validates CPU, verifies `cfg.ini_path_valid`/`cfg.ini_path_buf` before scaffolding, scaffolds files cwd-relative without writing `fun.ini`, calls `fun_dependency_init_settings` + `fun_dependency_init_project(config, ops, &settings)`, then prints the existing completion banner. Tests call the same split entry with a scratch `fun_config_init_with_ops` Config (exe_dir `work/exe`, with any CLI `--config:cpu` args supplied at Config creation) and a scratch cwd (via platform change-directory helper) plus injected ops, so `cmd_init` ordering, manifest path, and failure preservation are exercised directly rather than only through helper functions.
  - `src/main.c`: include/register `add`, `install`, `remove`, `list`; update `update` description to cover dependency updates. Total commands 12 <= 16.

### 2. Installed-state marker

- Location: `<vendor root>/<name>/.fun-installed`; production vendor root is `vendor` relative to the current working directory, matching installers' `"vendor"` default. Path composition uses `fun_package_validate_name`, `fun_package_compose_child`, and `fun_package_validate_path`; no string concatenation/parser.
- Format: exact bytes of the canonical rendered specification (`fun_dep_spec_render`), no trailing newline and no NUL, length 1..2048. Marker is not INI/JSON and is never parsed: read only compares bytes. Missing/larger/unreadable content is a mismatch, not an error.
- Raw-path file I/O: the marker module SHALL NOT call fundamental `fun_file_*` APIs (whose Windows backend rejects/truncates paths beyond `MAX_PATH`). After composing and validating the marker path, it SHALL call `fs_ops->write_marker_file`/`fs_ops->read_marker_file` from `FunPackageOps` (section 1), which use existing extended-length Windows raw paths and Linux raw-path syscalls so a valid 255-byte dependency name installs/checks identically on both platforms. Marker module remains platform-branch free.
- Validation and error mapping: validate arguments, canonical spec length 1..2048, name, vendor path, and composed marker path before filesystem work. A canonical spec length of 0 or >2048 SHALL return the distinct `FUN_PACKAGE_MARKER_ERR_INVALID_SPEC` (never `INVALID_PATH`); `fun_package_marker_error_message` provides a stable distinct non-empty message for every enum value including `INVALID_SPEC` (marker length error names the specification length, not the path). Name/path validation keeps `INVALID_NAME`/`INVALID_PATH`/`PATH_TOO_LONG`/`NULL_ARGUMENT`.
- Write (`fun_package_marker_write`): after validation, check destination `<vendor>/<name>` with `fun_package_entry_kind` is `FUN_PACKAGE_ENTRY_DIRECTORY` (otherwise `NOT_INSTALLED`); compose marker path; call `write_marker_file(marker_path, marker_path_length, canonical_spec, spec_length)`. Map `INVALID_PATH`/`PATH_TOO_LONG` to the matching marker errors, `OUT_OF_MEMORY` to `OUT_OF_MEMORY`, and `INVALID_DESTINATION`/`DESTINATION_EXISTS`/`IO` to `IO` (no stale bytes: the op truncates to exactly `spec_length` and refuses links/reparse points).
- Check (`fun_package_marker_check`): after validation, `entry_kind(vendor/<name>) != DIRECTORY` -> `MISSING` (do not follow links); otherwise compose marker path and call `read_marker_file(marker_path, marker_path_length, buffer, FUN_PACKAGE_MARKER_MAX_BYTES, &length, &read_status)` with a stack buffer of `FUN_PACKAGE_MARKER_MAX_BYTES` bytes. `MISSING`, `TOO_LARGE`, or `UNREADABLE` -> `MISMATCH`; `OK` -> `length == spec_length` and exact byte equality yields `INSTALLED`, otherwise `MISMATCH`. Op path/allocation errors map as for write (with `INVALID_DESTINATION`/`IO` -> `IO`, `OUT_OF_MEMORY` -> `OUT_OF_MEMORY`). Returns `OK` for all three states; validation/op errors return the corresponding marker error. Tests can override `write_marker_file`/`read_marker_file` in copied `FunPackageOps` to inject IO, unreadable, too-large, missing, or out-of-memory results deterministically.

### 3. Dependency collection and iteration

- Commands that traverse all dependencies use `fun_manifest_read(config, visitor, &collector, &diagnostic)` after copying each entry into a dynamically growing `Array` of records:
  ```c
  typedef struct {
      char name[FUN_MANIFEST_NAME_MAX_BYTES + 1];
      char value[FUN_MANIFEST_VALUE_MAX + 1];
  } FunDependencyRecord;
  ```
  `DEFINE_ARRAY_TYPE(FunDependencyRecord)` from `fundamental/array/array.h`, created with initial capacity 8 and grown by `fun_array_push`; destroy after use. No fixed dependency cap and no callback-scoped slices survive the callback. Allocation/push failure prints `Error: out of memory` and returns 1. If `fun_manifest_read` returns an error (including an enumeration-pass error after callbacks), discard the collection, format the diagnostic, and take no action; commands never act on a partially read manifest.
- Per-dependency canonical specification is rendered from the reparsed record value into a stack buffer `char canonical[FUN_MANIFEST_VALUE_MAX + 1]` (canonical rendering preserves or shortens length; buffer-too-small is an internal error).
- Diagnostics/output lines are never truncated: query `fun_manifest_format_diagnostic` / render with NULL output for required length, allocate exact `length + 1` via `fun_memory_allocate`, fill, emit via sink, free. Per-dependency row/error lines have bounded inputs (name <=255, ref <=255, digest 64) and use a checked stack buffer sized for those bounds; a formatting overrun is reported as an internal error, never silently truncated.

### 4. Pin construction and update/re-pin algorithm

- Pinned specification builder (shared by add and update; internal helper):
  - Inputs: parsed spec, `FunDependencyPin`.
  - GitHub: copy `spec->source` slice; choose reference: `pin.resolved_tag` when non-empty, else the original `spec->ref` commit case. The builder accepts a 40-hex commit reference in either uppercase or lowercase (`0-9A-Fa-f`) and normalizes each ASCII `A-F` to `a-f` in a local 40-byte buffer before emitting it; the commit case is used only when `resolved_tag` is empty and `spec->ref_length == 40` with all hex characters. Set `has_ref=1`; copy `pin.archive_sha256` into `digest`, `has_digest=1`; render via `fun_dep_spec_render`. A latest/tag install must have non-empty `resolved_tag`; a commit install must have a valid 40-hex ref; missing or malformed required pin data is reported as dependency failure.
  - Git: source slice; reference = `pin.resolved_commit` (must be lowercase 40 hex); `has_digest=0`; render.
  - File: render the parsed input spec unchanged (canonical; digest kept if supplied; installer ignores it).
  - Rendered length must be <= `CONFIG_INI_VALUE_MAX` (2048); otherwise fail before marker/manifest edit.
- No-argument update: collect records and validate manifest; for each record parse value:
  - GitHub: make `latest = *entry_spec` with `has_ref=0, ref=NULL, ref_length=0, has_digest=0`; install via ops; on install failure print `Error: <name>: <reason>`, increment failure count, and continue (installer rollback preserves old vendor tree/marker; manifest line untouched). On install success build pinned spec from `latest` + pin (resolved tag, archive digest); write marker. On marker failure print `Error: <name>: <reason>`, increment failure count, **skip the canonical comparison and manifest update for that dependency**, and continue with the next manifest record; the manifest line remains unchanged and the new verified tree remains with a stale/absent/unusable marker (no rollback). Only after marker success compare `pinned` bytes with canonical rendering of the recorded entry spec; if equal print `Up-to-date <name>`, else call `fun_manifest_update_dependency` (pre-replacement failure leaves old line byte-identical; post-replacement write error prints diagnostic/increments failure count and may leave the complete updated line on disk; verified tree/marker are not rolled back) and print `Updated <name> = <pinned>` only after success. Continue after every failure.
  - Git: no installer call, print `Skipped <name> (git)`.
  - File: no installer call, print `Skipped <name> (file)`.
  - Exit 1 iff failure count > 0.
- Named update (`argc == 3`): validate name (`fun_manifest_validate_name`; on failure emit the fixed safe error `Error: <fun_manifest_error_message(code)>`, never echoing the raw name), collect/validate manifest, reject setting (`Error: <manifest error message>: <name>`) and absent (`Error: dependency '<name>' is not in the manifest`). Parse recorded spec; file -> `Error: cannot re-pin file dependency '<name>'`. Before building/parsing the candidate, scan the raw reference argument: any byte `#` (the digest separator recognized by the spec parser) SHALL be rejected before candidate construction/parsing/install with `Error: invalid dependency specification: <fun_dep_spec_error_message(FUN_DEP_SPEC_ERR_INVALID_REFERENCE)>` (never echo raw invalid input), so a reference like `v1#sha256=<64hex>` can never be interpreted as a digest fragment. Build candidate bytes `source + "@" + reference` in an exact-size heap allocation and parse with `fun_dep_spec_parse` (validates empty/invalid/overlong refs and rejects `latest` on non-GitHub; no digest carried). On parse error print `Error: invalid dependency specification: <spec error message>` (never echo raw invalid input). Install candidate via ops; build pinned spec from candidate + pin; write marker; `fun_manifest_update_dependency`; on success print `Updated <name> = <pinned>`, exit 0. Any failure exits 1 after reporting; manifest edit is last. Failure state: verification failure preserves old vendor directory/marker and manifest line; marker failure leaves manifest line unchanged with the new verified tree and stale/absent marker; manifest edit failure follows the manifest module contract (pre-replacement failure leaves line byte-identical; post-replacement write error may leave the complete updated line on disk), with no rollback of a verified tree.

### 5. Exact command behavior, ordering, output, exit status

Common rules:

- Exit status 0 = success; 1 = any failure (usage, invalid name/spec, manifest diagnostic, install, marker, removal, memory).
- Manifest read/edit failure: format diagnostic with `fun_manifest_format_diagnostic` and emit it verbatim to stderr (it starts `fun.ini:` or `fun.ini:<line>:`); exit 1.
- Installer failure reason text: GitHub `fun_package_github_error_message`, git `fun_package_git_error_message`, file `fun_package_copy_error_message`.
- Sink production mapping: stdout sink -> `fun_console_write_line`, stderr sink -> `fun_console_error_line`.
- `Error: <name>: <reason>` never prints raw invalid user names except validated dependency/setting names.
- Standalone requested-name validation failures (`fun_manifest_validate_name` used before manifest reads by `remove` and named `update`) print only `Error: <fun_manifest_error_message(code)>` (for example `Error: Manifest dependency name is invalid`), with no raw name echo; preflight invalid-name failures in `add` go through the manifest diagnostic formatter verbatim, which escapes control bytes and carries key/value context.

Command order and output:

| Command | Ordering | stdout | stderr | Exit |
| --- | --- | --- | --- | --- |
| `fun add <spec>` | argc==2; parse spec (shared parser); derive default name; `fun_manifest_precheck_add` (all manifest/name/setting/duplicate/spec/target validation); install; pin; marker write; manifest add | `Added <name> = <pinned>` | usage `Error: usage: fun add <spec>`; invalid spec `Error: invalid dependency specification: <msg>`; no default name `Error: cannot derive a dependency name from this specification`; default-name buffer overflow `Error: dependency name is too long`; preflight diagnostic verbatim (including invalid name, setting conflict, duplicate, missing/linked target, and non-regular target errors); install/marker failure `Error: <name>: <reason>`; manifest add diagnostic verbatim (pre-replacement failure leaves manifest byte-identical; post-replacement write error may leave complete appended line) | 0/1 |
| `fun install` | argc==1; collect/validate manifest; per dep install -> marker write -> `Installed`; continue on failure | `Installed <name>` per success | usage `Error: usage: fun install`; manifest diag verbatim; per dep `Error: <name>: <reason>` (install or marker) | 0 if all succeeded; 1 if any failure |
| `fun remove <name>` | argc==2; validate name; collect/validate manifest; setting check; if line present call manifest remove (on failure abort immediately before vendor work and before stdout); if absent print warning; then remove real vendor dir if present else warning/non-dir warning; print removed if anything removed | `Removed <name>` once if line or directory removed (never on manifest line-removal failure) | usage `Error: usage: fun remove <name>`; invalid name `Error: <manifest message>`; setting `Error: <manifest message>: <name>`; manifest diag verbatim (including line-removal write failure; pre-replacement failure leaves manifest byte-identical, post-replacement write error may leave the complete deleted line on disk); absent line `Warning: dependency '<name>' is not in the manifest`; absent dir `Warning: vendor directory for '<name>' is absent`; non-dir `Warning: vendor/<name> is not a directory and was not removed`; vendor removal error `Error: <name>: <reason>` | 0 if only warnings; 1 on errors |
| `fun list` | argc==1; collect/validate manifest; per dep row to stdout then missing/mismatch warning to stderr | `<name>\t<kind>\t<identity>\t<state>` per dep in manifest order | usage `Error: usage: fun list`; manifest diag verbatim; missing `Warning: dependency '<name>' has no installed vendor directory (vendor/<name>)`; mismatch `Warning: dependency '<name>' installed copy does not match the manifest`; internal marker error `Error: <name>: <reason>` | 0 valid manifest (warnings allowed); 1 usage/manifest/internal error |
| `fun update` (no args) | argc==1; collect/validate manifest; per dep GitHub latest install -> marker -> manifest update if changed (install failure preserves old tree/line; marker failure skips that dependency's manifest edit and continues; manifest-edit failure follows module contract), git/file skipped; continue on failure | `Updated <name> = <pinned>` or `Up-to-date <name>`; `Skipped <name> (git)`; `Skipped <name> (file)` | manifest diag verbatim; `Error: <name>: <reason>` per failed GitHub dep (install/marker) or manifest update diag | 1 if any failure else 0 |
| `fun update <name> <reference>` | argc==3; validate name; collect/validate manifest; setting/absent checks; file reject; candidate parse; install; pin; marker; manifest update | `Updated <name> = <pinned>` | usage `Error: usage: fun update [<name> <reference>]`; errors listed in section 4; install/marker `Error: <name>: <reason>`; manifest diag verbatim | 0/1 |
| `fun init` | Config init + CPU validate + require resolved Config manifest path; scaffold cwd-relative (no manifest, no intermediate success banner); build settings from CPU; `fun_dependency_init_project`: fundamental install; pin; marker; render; write manifest at Config-resolved `ini_path_buf`; completion output only after success | scaffold progress lines up to skill creation; `Installed fundamental <resolved_tag>`; then completion banner (`V Project initialized successfully!`) and `Next steps:` block; on any failure stdout has no `Installed fundamental`, no completion banner, no `Next steps:` block | existing invalid CPU line; `Error: cannot resolve fun.ini path` when Config cannot capture manifest path; `Error: fundamental: <reason>` on install/marker failure; render error `Error: <message>`; write failure `Error: failed to write fun.ini` | 0/1 |

`list` derivation details:

- `kind`: spec transport `GITHUB_RELEASE` -> `github`, `GIT` -> `git`, `FILE` -> `file`.
- `identity`: build from canonical parsed spec: if `has_ref` append `@` plus ref bytes; if `has_digest` append `#sha256=` plus lowercase digest; if neither suffix exists emit `-`. Examples: `@v0.3.1#sha256=<64hex>`, `@<40hex>`, `@main`, `#sha256=<64hex>`, `-`.
- `state`: `fun_package_marker_check` with canonical rendered manifest spec: `INSTALLED` -> `installed`, `MISSING` -> `missing`, `MISMATCH` -> `mismatch`. Only manifest entries are listed; orphan vendor directories are ignored.
- Row formatting uses checked buffer sized from max name 255 + max identity 328 + kind/state/tabs; write to stdout via sink.

### 6. `fun init` rewiring and manifest path

- **Manifest path**: `fun init` MUST write the manifest to the exact Config-resolved path (`cfg.ini_path_buf`, i.e. `{exe_dir}/fun.ini`), the same path dependency commands and the manifest module use. It SHALL NOT write a cwd-relative `fun.ini` when the executable directory and cwd differ. Scaffold files (directories, `src/`, build scripts, `README.md`, skill) remain cwd-relative, matching existing scaffold behavior; the production `vendor` root is cwd-relative through default ops, while injected ops supply their own `ops->vendor` root. `cmd_init_execute` keeps the Config opened for app `fun` alive across the stage via `cmd_init_execute_with_config`; after CPU validation it checks `cfg.ini_path_valid` and non-empty `cfg.ini_path_buf` before scaffolding/installing and on failure emits `Error: cannot resolve fun.ini path` stderr, exits 1, installs nothing, and writes no manifest (the same check is repeated defensively inside `fun_dependency_init_project`). Tests exercise `cmd_init_execute_with_config` with a scratch Config whose exe_dir (`work/exe`) differs from the scratch cwd (`work/cwd`): manifest must appear only at `work/exe/fun.ini`, scaffold only under `work/cwd`.
- Keep existing CPU parsing/error behavior and scaffold file creation otherwise unchanged (directories, templates for `src/`, build scripts, `README.md`, skill). Remove the legacy `T_INI` include of `[dependencies]`/`fundamental = local`; do not write `fun.ini` in the scaffold step. Keep the existing `Writing configuration...` and `V Created configuration` progress lines unchanged, wrapping the remaining `README.md` scaffold write at that point (they are progress output only, not the manifest-write or success banner; they may print before later failure just like other scaffold progress lines). Remove the existing intermediate `V Project initialized successfully!` banner and `Vendoring fundamental library...` line from the scaffold phase; print success/completion lines only after `fun_dependency_init_project` succeeds. On any failure (unresolved path, invalid CPU, install, marker, render, write), stdout contains no `Installed fundamental`, no `Project initialized successfully!` banner, and no `Next steps:` block (scaffold progress lines printed before the failure may remain); stderr carries the error line.
- Build settings with `fun_dependency_init_settings(cpu, &settings)`: `name = my-project`, `version = 0.1.0`, `description = My fundamental CLI app`, `entry = src/main.c`, `output = app.exe`, `standard = -nostdlib`, `flags = -fno-builtin -fno-exceptions`, `cpu = <configured/default avx512>`. `cmd_init` supplies the CPU string read from the existing Config option/default and validates it before settings; tests call the same helper with `avx2` to prove configured CPU rendering.
- Call `fun_dependency_init_project(&cfg, ops, &settings)` after scaffold files and before any completion output; sequence inside the helper:
  1. Check `config != NULL`, `config->ini_path_valid`, and `config->ini_path_buf[0] != '\0'`; on failure emit `Error: cannot resolve fun.ini path` stderr and return 1 without install/write.
  2. Parse `github://nebojsa-simic/fundamental@latest` with name `fundamental` and install through the supplied `ops->install(spec, name, ops->vendor, ops->vendor_length, ops->fs_ops, ops->context)` callback and sink table. Production `cmd_init_execute` passes `fun_dependency_default_ops()` (vendor `"vendor"`, real GitHub release archive, console sinks); tests pass fake ops with a scratch `ops->vendor`. The helper SHALL use supplied `ops` for install, sinks, and vendor root throughout, never hardcoding production ops or `vendor`. The existing GitHub installer extracts only `arch/`, `include/`, and `src/` entries and skips docs/README/skills; do not expect other release files.
  3. Require success with non-empty `resolved_tag` and 64 lowercase hex `archive_sha256`; build pinned bytes `github://nebojsa-simic/fundamental@<tag>#sha256=<digest>`; write marker through the marker helper at `<ops->vendor>/fundamental/.fun-installed` (production `vendor/fundamental/.fun-installed`) with those bytes. On failure emit `Error: fundamental: <reason>` stderr and return 1 without touching the manifest.
  4. Render manifest with `fun_manifest_render` and one dependency `fundamental = <pinned_spec>`: query exact length with NULL output, allocate `len+1`, validate/render; on failure emit `Error: <manifest error message>` stderr and return 1 without touching the manifest.
  5. Write the rendered bytes to `config->ini_path_buf` through the fundamental file API with `FUN_FILE_WRITE | FUN_FILE_TRUNCATE` (open, write full bytes at offset 0, close; check every completion). On failure emit `Error: failed to write fun.ini` stderr and return 1; no success/completion line is printed. Because this is an in-place truncating write, a mid-write failure may truncate or partially overwrite an existing manifest; pre-write byte-identity is guaranteed only for failures in steps 1-4 (unresolved path, install, marker, render).
  6. On success print `Installed fundamental <resolved_tag>` stdout via `ops->write_stdout` and return 0; `cmd_init_execute_with_config` then prints the existing completion banner/next steps and returns 0.
- Failure artifacts and output: install/marker/render failures happen before opening/truncating the manifest path, so an absent manifest is not created and a pre-existing manifest (legacy or flat, at the Config-resolved path) stays byte-identical; scaffold files already written remain. A manifest write failure returns 1 with the error line and suppresses all success/completion/footer output (`Installed fundamental`, `Project initialized successfully!` banner, and `Next steps:` block are absent from stdout; scaffold progress lines printed before the failure may remain).
- Existing `src/fun/vendor.c`/`fun_vendor_fundamental` is not invoked by init/update; no new VERSION file is produced.

### 7. Build-script and integration points

- `build-windows-amd64.bat` and `build-linux-amd64.sh`: add sources `src/commands/cmd_add.c`, `src/commands/cmd_install.c`, `src/commands/cmd_remove.c`, `src/commands/cmd_list.c`, `src/package/marker.c`, `src/package/dependency.c` (both scripts explicitly; no duplicate/missing entries).
- `src/main.c`: includes/registrations for the four new commands; existing `update` registration remains with updated description.
- No changes to `src/build/*`, `arch/build/*`, or existing installer algorithms beyond `github.c` result digest; `arch/package/windows-amd64/copy.c` and `arch/package/linux-amd64/copy.c` gain only the raw-path marker read/write ops (already listed in both main build scripts and test build scripts). Build script generation already scans `vendor/<name>` and skips root `.fun-` entries; the marker is a file inside a dependency and is ignored by source scanning. `fun build` continues to read manifest via config getters and writes no manifest (test proves byte identity).

### 8. Deterministic test strategy

- **Shared suite `tests/dependency-commands/`**: `test.c`, `platform.h`, `platform-windows-amd64.c`, `platform-linux-amd64.c`, `build-windows-amd64.bat`, `build-linux-amd64.sh` following the `tests/manifest` test-harness pattern (scratch dir, platform file/dir helpers including change-cwd, `cli_main` wrapper, `-DFUN_INI_TEST_SEAMS` where config faults are needed).
  - **Link/junction fixtures (concrete platform helper contract)**: both `tests/dependency-commands/platform.h` and extended `tests/manifest/platform.h` expose capability-aware link creation, reusing the existing pattern from `tests/git-dependency`/`tests/file-dependency-copy`:
    ```c
    typedef struct { TestStatus status; } TestCreateResult; /* OK, SKIP, FAIL */
    TestCreateResult test_platform_create_dir_link(const char *link_path,
                                                   const char *target);
    ```
    Windows implementation tries `CreateSymbolicLinkW` with `SYMBOLIC_LINK_FLAG_DIRECTORY` (including flag `0x2` if required) and falls back to creating a directory junction via `FSCTL_SET_REPARSE_POINT` + `IO_REPARSE_TAG_MOUNT_POINT` (the `tests/git-dependency` Windows helper, no elevation needed), returning `SKIP` when neither capability is available; Linux uses `symlink(target, link_path)` and returns `SKIP` on EPERM/unsupported. Tests treat `OK` as available, `SKIP` as skip that link-specific assertion (consistent with existing suites), and `FAIL` as failure; regular-file/non-directory cases are always tested with a plain file fixture.
  - **Read-only fixture helper (concrete platform helper contract)**: both platform files expose the same capability-aware pair:
    ```c
    TestStatus test_platform_make_file_readonly(const char *path);
    TestStatus test_platform_restore_file_writable(const char *path);
    ```
    Windows sets `FILE_ATTRIBUTE_READONLY` and verifies a `GENERIC_WRITE` open is refused (closing any handle if unexpectedly opened); Linux sets mode `0444` and verifies an `O_WRONLY` open without `O_TRUNC` is refused (closing it if unexpectedly opened). Return `OK` only when the write refusal was verified, `SKIP` when the process can still write (for example Linux root, where `O_WRONLY` succeeds; the test closes the probe without truncating and restores mode), and `FAIL` on unexpected platform errors. Tests skip only the pre-existing-sentinel read-only subcase on `SKIP` and always run the resolved-manifest-parent-missing write-failure subcase (no capability needed). Cleanup always calls `test_platform_restore_file_writable` before removing scratch files.
  - Test binary initializes a scratch `Config` for app `fun` with `fun_config_init_with_ops` and `get_exe_dir` pointing to the scratch project, so commands operate on scratch `fun.ini` and scratch vendor root (ops overridden with `vendor = "work/vendor"`). For init/CPU tests that pass `--config:cpu=avx2` into `fun_config_init_with_ops`, the test supplies a non-NULL `FunConfigInitOps.cli_parse` wrapper calling `fun_cli_parse_args` from internal `config/cliParser.h` (production `config_production_cli_parse` is static in `config.c`) and links `vendor/fundamental/src/config/cliParser.c`. Because `manifest.c` is compiled with `-DFUN_INI_TEST_SEAMS`, `test.c` defines `void fun_manifest_test_between_passes(void)` (no-op or scenario hook, same as `tests/manifest/test.c`).
  - `cmd_init_execute_with_config` is linked into this suite (with the generator/CPU-parse sources it needs, mirroring `tests/github-dependency-archive` build scripts) and tested directly with a scratch Config (`get_exe_dir` -> `work/exe`), scratch cwd (`work/cwd`, changed via platform helper), and injected fake ops; helper-level `fun_dependency_init_project` tests cover the same ordering seam for focused assertions.
  - `FunDependencyOps` test table uses production `fun_package_default_ops()` for real marker/manifest/file operations and a fake `install` callback + capture sinks: fake records calls, simulates success by creating `ops->vendor/<name>` and returning scripted pins, or returns scripted GitHub/git/file errors without touching vendor; marker failures are induced by making `.fun-installed` a directory. Tests assert stdout/stderr line arrays, return codes, manifest bytes (before/after), marker bytes/presence, vendor presence, and installer call order/count.
  - **Manifest-edit fault approach (implementable, no fundamental changes)**: pre-replacement command failures are forced deterministically by arming existing `-DFUN_INI_TEST_SEAMS` scanner failure (`fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED)`) inside the fake install success callback: after install/marker, the final manifest validation/read fails before any writer call and the original manifest stays byte-identical (command reports read/config diagnostic and exits 1; verified tree/marker remain under the no-rollback contract). Post-replacement writer errors are forced with `fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED)` after opening the lazy stream via a config getter (test context holds the scratch `Config *`): the writer replaces the file with the complete edit and returns `CONFIG_WRITE`; tests assert command error/exit 1 and the complete appended/updated line on disk (no rollback), matching the manifest module contract. `fun_config_test_reset_ini_seams()` runs between cases. Existing `tests/manifest/test.c` covers the module-level pre-replacement byte-identity guarantee across writer cases. For `fun remove`, which has no install callback, the line-removal failure test opens the lazy stream and uses `fun_config_test_set_close_failure(mode, 1, ...)` before invoking the command: line deletion completes on disk (post-replacement error), command reports the manifest diagnostic/exit 1, aborts before vendor deletion, leaves the vendor directory untouched, and prints no `Removed <name>` stdout; pre-replacement remove failures follow the module contract covered by `tests/manifest` and the invalid-manifest scenario.
  - Marker tests: exact canonical bytes, truncation of longer existing marker, missing destination directory (not-installed result), missing/mismatch/oversized marker, non-directory destination, link/reparse destination not followed (via `test_platform_create_dir_link`), marker file itself being a symlink/reparse point inside a real vendor directory (mismatch, target not inspected), unreadable marker (mismatch), uppercase manifest digest canonical match, canonical spec length 0 and 2049 returning distinct `INVALID_SPEC` (not `INVALID_PATH`) without filesystem changes with distinct error message, and copied-`FunPackageOps` seam overrides for `write_marker_file`/`read_marker_file` injecting IO/OUT_OF_MEMORY/unreadable/too-large/missing results. Long-name coverage: a valid 255-byte dependency name marker write/check through the real default ops succeeds on Windows (extended-length raw path) and Linux, and `fun install`/`fun list` report the 255-byte dependency installed; marker read/write does not call fundamental `fun_file_*`.
  - Manifest precheck tests: valid add leaves manifest untouched/no writer; duplicate, setting conflict, invalid name, invalid/unrepresentable/overlong spec; invalid manifest line-numbered error; missing, symlink/reparse (via `test_platform_create_dir_link`), uncaptured Config path -> `NOT_FOUND`; directory/other non-regular -> `CONFIG_WRITE`; invalid name/spec on missing or directory target returns validation error before target probe; NULL config/name/spec -> `NULL_ARGUMENT` with line-0 diagnostic and no file access; target files/dirs left unchanged.
  - Add tests: add file with real installer fixture; add GitHub/git with fake pins including uppercase 40-hex commit normalization; preflight rejections call zero installers and leave manifest/vendor unchanged; add install failure and marker failure leave manifest byte-identical; pre-replacement manifest validation/read failure leaves manifest byte-identical; post-replacement close-error leaves complete appended line on disk with error/exit 1; no standalone invalid-name test under add.
  - Install tests: multi-kind success/markers, install leaves manifest byte-identical on success/failure and does not rewrite unpinned or pinned lines, two broken dependencies both reported and later dependency continues, marker failure reported and remaining dependencies continue, empty manifest, invalid manifest, 64-dependency install order/no drops.
  - Remove/list tests: remove line+vendor, absent line/vendor warnings exit 0, non-directory and link (via `test_platform_create_dir_link`) entries not followed, setting/invalid name (including safe fixed standalone invalid-name stderr), invalid manifest, vendor removal failure; remove manifest line-removal write failure via open-lazy-stream close-failure seam reports diagnostic/exit 1, aborts before vendor deletion, leaves vendor directory untouched, prints no `Removed <name>`, and matches manifest contract (complete deleted line on disk for post-replacement error); list rows/identities for all kinds/partial suffixes, missing/mismatch warnings, uppercase digest canonical match, list leaves manifest byte-identical on success/failure, 64-dependency ordering for both `list` and `install`.
  - Update tests: no-arg GitHub advancement, only-advanced-lines change, wrong-digest repair, git+file skipped, installation failure aggregation/continuing preserving old line/vendor/marker, unchanged `Up-to-date`, missing tag; post-install marker failure leaves new verified tree with stale/absent marker and old line; pre-replacement manifest failure leaves old line byte-identical, post-replacement close-error leaves complete updated line on disk with error/exit 1 (no rollback); invalid manifest and valid empty dependency list (prints nothing exit 0); named GitHub re-pin with explicit tag, `latest`, and uppercase/lowercase 40-hex commit references, named git re-pin, file reject, reference containing `#` rejected before install, invalid ref no install, safe standalone invalid-name stderr, missing/setting/invalid manifest, verification/marker/manifest failure states.
  - Init tests through `cmd_init_execute_with_config` (direct `cmd_init` seam with scratch Config exe_dir `work/exe`, scratch cwd `work/cwd`, injected fake ops) and focused helper tests via `fun_dependency_init_settings`/`fun_dependency_init_project`: success writes flat manifest and matching marker, writes manifest only at `work/exe/fun.ini` with no `work/cwd/fun.ini`, scaffold files under `work/cwd`, vendor `arch/include/src` expectation plus marker equals pinned, stdout has `Installed fundamental <tag>` then completion banner/`Next steps:`; existing legacy manifest replaced only on success; install failure, marker failure, and render failure (invalid settings) leave an existing sentinel manifest at `work/exe/fun.ini` byte-identical and create none when absent, with stdout free of `Installed fundamental`/completion banner/`Next steps:`; direct `cmd_init_execute_with_config` write failure (resolved manifest parent missing, and pre-existing sentinel `work/exe/fun.ini` made unwritable via capability-checked platform read-only helper) reports `Error: failed to write fun.ini`, exit 1, no success/completion output, and no byte-identity assertion for write failure; configured `cpu = avx2` rendering via init settings; initialized fundamental line then no-arg `fun_dependency_update` advances it via the normal GitHub update path; unresolved Config path fails before install/manifest.
  - Test build scripts explicitly list new sources (`src/package/marker.c`, `src/package/dependency.c`, `src/commands/cmd_init.c`, build generator/detector/platform sources needed by `build_cpu_target_parse`, `manifest.c`, `spec.c`, `copy.c`, `git.c`, `github.c`, arch copy, `vendor/fundamental/src/config/cliParser.c`, needed fundamental config/file/crypto/compression/archive/http/tls/process/dns/async/memory/string/console/filesystem/stream/platform subset) plus test/platform files; both Windows and Linux scripts mirror each other.
- **CLI command tests (required, offline)**: `tests/dependency-commands/cli-windows-amd64.bat` and `cli-linux-amd64.sh` copy the built `fun.exe`/`fun` into a scratch project, create a local `file://` fixture, write a minimal valid flat `fun.ini` fixture (exact expected bytes recorded in the script: the eight setting lines, blank line, `; dependencies`, and either no dependency for `add`/`install`/`build` checks or known dependency lines plus matching markers/vendor for `list`/`remove`; `fun init` is not used to seed because it needs network and `fun add` rejects a missing manifest), and run `fun add`, `fun install`, `fun list`, `fun remove`, plus wrong-usage cases for all five commands including `update` (`fun update name`, `fun update a b c`, `fun list extra`), invalid spec/name, duplicate/missing cases, and `fun init --config:cpu=bogus` with absent and pre-existing sentinel `fun.ini` (asserts no manifest written/created and stdout free of completion lines); check exit codes, stdout/stderr files, manifest bytes against the recorded fixture/expected post-command bytes, marker bytes, and vendor tree. No network or git required. GitHub/git command paths stay covered by the injected-ops suite.
- **Focused build integration in CLI scripts**: snapshot `fun.ini` and marker files (present/absent dependencies) before and after `fun build` in a scratch project with a dependency line, assert `fun.ini` byte-identical, no marker created/modified, and generated build script includes every installed vendor include path.
- **Existing tests updated**: `tests/github-dependency-archive/test.c` adds assertions for `archive_sha256` on every success/failure case and stale clearing; `tests/manifest/test.c` adds tests for `fun_manifest_validate_name` and `fun_manifest_precheck_add` including the target probe states (using the new capability-aware `test_platform_create_dir_link` helper added to `tests/manifest/platform.h/.c`) and NULL arguments. Their existing build scripts already link modified sources; no source-list change needed unless new includes/sources are added.
- Implementation verification in tasks covers building and running the new/updated focused suites and offline CLI scripts on the current platform; the full cross-platform matrix and smoke sweep remain with the QA gate.

## Risks / Trade-offs

- Pinned GitHub spec (`source + @tag + #sha256=...`) can exceed the 2048-byte manifest value limit when the source is near the limit; both add/update check the rendered pinned length before marker/manifest edits, fail cleanly with manifest unchanged, and report the error. No truncation.
- Marker write after install and before manifest edit means a crash/write failure can leave a new vendor tree with a new/absent marker while the manifest still has the old line; `list` reports `mismatch` and `install`/`update` repairs it. This preserves the no-unverified-manifest invariant and avoids manifest edits before verification.
- Preflight validation and the final manifest edit are separate reads of the manifest; config writer revalidates on edit. The read-only target probe (Config-resolved `ini_path_buf` + `entry_kind`) is also a best-effort pre-check and not a lock: a path that changes between precheck and the final add is caught by the config writer, which remains authoritative; pre-replacement failures leave the manifest byte-identical while post-replacement errors (for example lazy-handle close failure) report failure with the complete edit already on disk. Concurrent edits can cause the final edit to fail after verification; the verified vendor copy and marker follow the no-rollback contract and `list` reports mismatch until repaired by rerunning the command/install.
- Extending `FunPackageGithubResult` changes struct layout; all builds compile every source explicitly, and the GitHub test suite is updated for the new field. No binary compatibility promise outside this repo.
- `fun init` now requires network access and fails with exit 1 when GitHub is unavailable (old behavior warned and exited 0); offline users see the error and can retry. Failures before the manifest write (install, marker, render) preserve a pre-existing manifest byte-for-byte; a failure during the in-place manifest write reports an error with no byte-identity guarantee.
- `.fun-installed` is ignored by source scanning because scanning only traverses `src/` and `arch/`; marker bytes cannot affect compilation. Marker content is bounded (1..2048 bytes) and marker file read/write goes through new raw-path `FunPackageOps` operations in the existing Windows/Linux copy backends (extended-length Windows paths and no-follow checks), avoiding fundamental `fun_file_*` MAX_PATH limits for 255-byte dependency names; no new parser surface, libc shim, or shared-module platform branch is introduced.
