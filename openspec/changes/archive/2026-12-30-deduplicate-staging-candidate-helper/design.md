# Design

## Context

See `proposal.md` - Why. The settled explore decisions are binding; this document records how they are realized.

Current state in `src/package/copy.c`:

- `fun_package_create_staging()` (used by `src/package/github.c` and `src/package/git.c`) loops `index` over `FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS` (64): compose `.fun-stage-<hash>-<n>`, `fun_package_validate_path` the candidate, check `fun_package_entry_kind` is `FUN_PACKAGE_ENTRY_MISSING`, then call `ops->create_directory`. Success copies the candidate to the output; `DESTINATION_EXISTS` retries; any other creation error returns `FUN_PACKAGE_COPY_ERR_IO`; exhaustion returns `FUN_PACKAGE_COPY_ERR_IO`.
- `fun_package_install_file_at()` repeats the same enumeration/kind check inline, then calls `fun_package_copy_tree_with_ops(ops, raw_source, raw_length, candidate, candidate_length)`. Success stops staging; `DESTINATION_EXISTS` retries; any other copy error calls `ops->remove_tree(candidate, candidate_length)` and yields `IO` if removal fails, otherwise the copy error. On no staged candidate the installer calls `fun_package_cleanup_vendor(ops, vendor_created, vendor, vendor_length, staging_error)` and returns that result.

Expanded scope (user-requested during round-01 QA): `tests/lexer` and `tests/tokenizer` fail to build/test against current vendored fundamental on both Windows and Linux (reproduced at base `6e23d7c`). Their build scripts and entry points predate the current vendored layout:

- Windows scripts still compile `vendor/fundamental/src/startup/startup.c` with `-mno-stack-arg-probe -e main`, which pulls config/signals (`fun_config_init`, `fun_signals_install_handlers`, `g_config`) not linked by these suites, and omit `arch/file/windows-amd64/fileHandle.c`. Current `arch/startup/windows-amd64/windows.c` is the freestanding `mainCRTStartup` startup that calls `int cli_main(int argc, const char **argv)`, while both tests define `int cli_main(void)`.
- Linux scripts use hosted gcc, omit `fileHandle.c` and console/filesystem/platform modules, and the tests define `cli_main` although the Linux hosted CRT needs `main`.
- Baseline `6e23d7c` fails both suites on both platforms with linker undefined references (for example `file_result_*`, `file_ring_write_context`, `fun_config_init`, `g_config`).

Constraints:

- All shared logic is freestanding C17 (`-nostdlib`, no C stdlib), caller-allocated fixed buffers (`FUN_PACKAGE_PATH_MAX_BYTES`), and accesses the filesystem only through `FunPackageOps`.
- Tests (`tests/file-dependency-copy`, `tests/github-dependency-archive`, `tests/git-dependency`) inject ops callbacks that match paths and counts, so the `ops` call sequence for both installers must stay behaviorally equivalent. For GitHub/git the sequence is unchanged; for the file installer the only accepted difference is one additional pure `validate_path(candidate)` call per tried candidate at helper level (see Decision 2), with all other ops calls and their order unchanged.
- `file_dependency_copy` already pre-validates all 64 staging/backup candidates in `fun_package_validate_install_paths()` before any mutation; the helper's uniform validation step is pure and changes no observable behavior, result, or error code.
- Swap/backup candidate loops in `copy.c` remain untouched; only the two staging-candidate loops are deduplicated.
- Lexer/tokenizer shared test sources must remain platform-neutral (no `#ifdef`); platform entry points follow existing repo `platform-<os>-<arch>.c` conventions, and Linux `.sh` scripts keep LF line endings per `.gitattributes`.

## Goals / Non-Goals

**Goals:**

- One shared internal helper owns staging candidate enumeration (`0..63`), composition, validation, kind check, missing-only populate dispatch, `DESTINATION_EXISTS` retry, and exhaustion error.
- `fun_package_create_staging()` keeps its exact signature and GitHub/git semantics.
- `fun_package_install_file_at()` keeps its exact error/cleanup/rollback behavior and `ops` call outcomes/order, with the single accepted call-sequence difference being one additional pure helper-level `validate_path(candidate)` before candidate `entry_kind` (and the resulting duplicate validation inside `copy_tree_with_ops`), which is prevalidated and has no observable behavior or error-code change.
- Make `tests/lexer` and `tests/tokenizer` build and pass on Windows and Linux with minimal entry-point/platform-file/build-script repairs and no changes to test assertions or cases.
- Keep implement-task verification focused; QA gate owns the full Windows + Linux matrix.

**Non-Goals:**

- Do not change staging/backup candidate naming, hash, index range, or exhaustion error.
- Do not deduplicate or alter the swap/backup candidate loops.
- Do not change manifest handling, GitHub/git error mapping, rollback logic, or public APIs.
- Do not add tests or edit existing package/CLI test logic or assertions; lexer/tokenizer edits are limited to the test entry point signature, new platform entry files, and build scripts.
- Do not modify `vendor/fundamental/` to accommodate stale test suites; adapt the test build scripts/entry points to the current vendored library.
- No spec deltas (`skip_specs: true`); existing capability specs remain the behavior contract.

## Decisions

### 1. Shared helper with a populate callback

Add to `src/package/copy_internal.h`:

```c
typedef FunPackageCopyError (*FunPackageCandidatePopulator)(
    const FunPackageOps *ops, const char *candidate, size_t candidate_length,
    void *context);

FunPackageCopyError fun_package_select_staging_candidate(
    const FunPackageOps *ops, const char *vendor, size_t vendor_length,
    const char hash_hex[16], FunPackageCandidatePopulator populate,
    void *context, char *staging_path, size_t *staging_length);
```

Implementation in `src/package/copy.c` loops `index` from `0` to `FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS - 1`:

1. `fun_package_compose_candidate(candidate, &candidate_length, vendor, vendor_length, ".fun-stage-", 11, hash_hex, index)`; non-OK returns as-is.
2. `fun_package_validate_path(ops, candidate, candidate_length)`; non-OK returns as-is.
3. `fun_package_entry_kind(ops, candidate, candidate_length, &kind)`; non-OK returns as-is; if `kind != FUN_PACKAGE_ENTRY_MISSING`, `continue` without invoking the populator.
4. Invoke `populate(ops, candidate, candidate_length, context)`:
   - `OK`: copy candidate and length into the caller outputs and return `OK`.
   - `DESTINATION_EXISTS`: `continue` to next candidate.
   - Any other error: return it as-is.
5. After 64 candidates: return `FUN_PACKAGE_COPY_ERR_IO`.

Argument checks in the helper (`ops`, `vendor`, `hash_hex`, `populate`, `staging_path`, `staging_length` NULL -> `FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT`) are defensive for internal callers. `fun_package_create_staging()` retains its own public entry checks before delegating (`ops/vendor/hash_hex/staging_path/staging_length == NULL` -> `NULL_ARGUMENT`; `ops->create_directory == NULL` -> `IO`), so its existing contract is unchanged.

Candidate composition uses a local stack candidate buffer and writes `staging_path`/`*staging_length` only on success; callers only inspect outputs on success. Alternative: return the selected index and let callers recompose; rejected because it duplicates composition and validation and complicates the populator contract. Alternative: a mode enum (`create` vs `copy`) in one helper; rejected because it couples installers in `copy.c` and would duplicate failure cleanup rather than letting each populator own its error mapping.

### 2. Populator callbacks and preserved ops call sequence

Binding call sequence for the helper: `compose -> validate_path(candidate) -> entry_kind(candidate) -> populator`.

- **Exclusive-create populator (for `fun_package_create_staging`)**: calls `ops->create_directory(candidate, candidate_length)`; returns `OK`/`DESTINATION_EXISTS` unchanged and maps any other error to `FUN_PACKAGE_COPY_ERR_IO`. Matches current `create_staging` behavior (including mapping arbitrary creation errors to `IO`).
- **Copy-tree populator (for `fun_package_install_file_at`)**: calls `fun_package_copy_tree_with_ops(ops, raw_source, raw_length, candidate, candidate_length)`; on `OK` returns `OK`; on `DESTINATION_EXISTS` returns `DESTINATION_EXISTS`; otherwise calls `ops->remove_tree(candidate, candidate_length)` and returns `removal != OK ? IO : copy_error`.

Former file-installer inline sequence: candidate compose -> `entry_kind(candidate)` -> `copy_tree_with_ops` (`validate_path(source)` -> `validate_path(candidate)` -> `source_kind` -> `entry_kind(candidate)` -> `create_directory`) -> on non-`DESTINATION_EXISTS` copy error `remove_tree(candidate)`. New sequence via the helper: candidate compose -> `validate_path(candidate)` (helper) -> `entry_kind(candidate)` (helper) -> `copy_tree_with_ops` (`validate_path(source)` -> `validate_path(candidate)` -> `source_kind` -> `entry_kind(candidate)` -> `create_directory`) -> on non-`DESTINATION_EXISTS` copy error `remove_tree(candidate)`. The only call-sequence difference is the additional pure helper-level `validate_path(candidate)` before the helper's `entry_kind(candidate)`: a tried missing candidate is now validated twice (once by the helper, once inside `copy_tree_with_ops`), and that extra helper `validate_path(candidate)` now occurs before source validation (previously the candidate was validated only inside `copy_tree_with_ops`, after source validation). The helper `entry_kind(candidate)` ordering before source validation is unchanged from the former inline loop. GitHub/git sequence is unchanged: compose -> validate -> `entry_kind` -> `create_directory`.

The extra helper-level `validate_path(candidate)` in the file installer is the same check `fun_package_validate_install_paths` already performed pre-mutation with the same ops table; it preserves the uniform helper sequence and cannot change results, error codes, or observable behavior for valid candidates. No existing injected test fails on it: the file suite's `validate_path` injection (`injected_validate_path`) does not count calls; it fails whenever the path contains `"/child"`, which no `.fun-stage-` candidate path contains. The GitHub/git path already validated candidates this way.

### 3. Call-site refactors and cleanup precedence

- `fun_package_create_staging()` keeps its exact signature and delegates to `fun_package_select_staging_candidate()` with an exclusive-create populator that takes `context == NULL` and does not use it (the populator receives `ops` directly as its first argument). On failure it returns the helper result (`IO` on any creation failure or exhaustion, `NULL_ARGUMENT` on bad arguments). `github.c` and `git.c` are untouched.
- `fun_package_install_file_at()` replaces the inline `for` loop with one helper call using a context holding `ops`, `raw_source`, `raw_length`. If the helper returns non-OK, it returns `fun_package_cleanup_vendor(ops, vendor_created, vendor, vendor_length, helper_error)`, matching the current `staging_error` + `cleanup_vendor` path exactly (exhaustion yields `IO`). On success staging continues unchanged: destination revalidation, `fun_package_swap_staged`, staging cleanup, and `cleanup_vendor` precedence are untouched.
- Non-`DESTINATION_EXISTS` copy errors still perform the post-copy `ops->remove_tree(candidate)` call even though `copy_tree_with_ops` already cleans partial destinations; preserving this duplicate call and its `IO` override matches existing cleanup precedence and injected call expectations.

### 4. Spec delta handling

Set `skip_specs: true` in `.openspec.yaml`. The staging helper change is a pure internal refactor with no externally visible behavior change; existing `file-dependency-copy`, `github-dependency-archive`, and `git-dependency-install` specs already define staging naming, install, rollback, and error behavior. The expanded lexer/tokenizer slice repairs test harness entry points and build scripts only, with no product behavior or test-assertion change. Do not add or modify requirements for internal helper structure or test build plumbing.

### 5. Lexer and tokenizer suite entry points and build scripts

Root cause: both suites predate the current vendored fundamental startup/file/console/filesystem/platform layout (see Context). Repair design, verified in a scratch copy on Windows AMD64 and WSL Fedora ext4:

- **Shared test entry point**: rename `int cli_main(void)` to `int test_main(void)` in `tests/lexer/test.c` and `tests/tokenizer/test_tokenizer.c`. No other test source changes and no `#ifdef` in shared test files.
- **Platform entry files**: add `platform-windows-amd64.c` and `platform-linux-amd64.c` for each suite. Windows defines `int cli_main(int argc, const char **argv)` (ignoring args) calling `test_main()`; Linux defines `int main(void)` calling `test_main()`. Each declares `int test_main(void);`. This matches existing repo platform-file conventions and the current `arch/startup/windows-amd64/windows.c` contract.
- **Windows build scripts** (`tests/lexer/build-windows-amd64.bat`, `tests/tokenizer/build-windows-amd64.bat`): use the modern freestanding flags matching other tests (`-nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables -e mainCRTStartup -mconsole`), remove `-mno-stack-arg-probe` and `%VENDOR%\src\startup\startup.c`, keep `%VENDOR%\arch\startup\windows-amd64\windows.c`, add `platform-windows-amd64.c`, and add `%VENDOR%\arch\file\windows-amd64\fileHandle.c` after `fileWriteRing.c`.
- **Linux build scripts** (`tests/lexer/build-linux-amd64.sh`, `tests/tokenizer/build-linux-amd64.sh`): stay hosted gcc like other Linux tests; add `platform-linux-amd64.c`, `arch/file/linux-amd64/fileHandle.c` (relative path per script style), and console/filesystem/platform sources mirroring the Windows suite lists: `src/console/console.c`, `arch/console/linux-amd64/console.c`, `src/filesystem/path.c`, `file_exists.c`, `file_size.c`, `arch/filesystem/linux-amd64/path.c`, `file_exists.c`, `file_size.c`, `directory.c`, `src/platform/platform.c`, `arch/platform/linux-amd64/platform.c`. Preserve LF line endings in `.sh` files (`.gitattributes` enforces `*.sh` LF).

Alternatives rejected: re-adding `src/startup/startup.c` plus config/signals/linker stubs would keep tests on a stale startup path and add unrelated modules; converting Linux tests to freestanding startup would diverge from all other Linux tests; editing `vendor/fundamental/` is forbidden and unnecessary; keeping `cli_main(void)` would require altering the vendored Windows startup contract.

Spike verification in a patched scratch copy of HEAD: Windows both suites build and run (`All lexer tests passed!`, `All tokenizer tests passed!`, exit 0); Linux WSL Fedora ext4 both suites build and run with the same pass messages and exit 0; existing package suites unchanged.

## Risks / Trade-offs

- [Injected ops call-order/count differences in tests] -> Keep the GitHub/git helper sequence identical to the former `create_staging` loop (compose -> validate -> `entry_kind` -> `create_directory`) and keep the file installer's other ops calls/order (including the post-copy `remove_tree` call) identical; the only accepted difference is the additional pure helper-level `validate_path(candidate)` before candidate `entry_kind`, plus its duplicate inside `copy_tree_with_ops`. Verify `tests/file-dependency-copy`, `tests/github-dependency-archive`, and `tests/git-dependency` build scripts and binaries on the current platform with no test edits.
- [Behavior drift hidden by mocked ops (error mapping/cleanup precedence)] -> Create populator maps non-retry creation errors to `IO`; copy populator preserves `remove_tree` failure override; file installer keeps `cleanup_vendor` only on staging failure; inspect final diff against the old inline loop line by line and confirm the only sequence change is the additional helper `validate_path(candidate)`.
- [File installer double-validates staging candidates] -> Harmless and consistent with settled helper sequence; pre-validation in `fun_package_validate_install_paths` already rejects bad candidates before mutation, so the helper and `copy_tree_with_ops` checks only repeat the same pure ops validation with no behavior or error-code change.
- [Linux filesystem semantics (symlink/reparse, collision, permissions) differ on 9p mounts and no Linux baseline was captured in explore] -> QA gate must run Linux suite verification on ext4/tmpfs (for example WSL ext4), not `/mnt/c`, and if any Linux failure appears, rerun/compare the same suite at base commit `6e23d7c` (separate worktree or checkout) to classify it as pre-existing baseline behavior versus a regression from this change.
- [Scope creep into swap/backup candidate enumeration] -> Explicitly out of scope; leave the other `FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS` loops in `copy.c` unchanged and confirm via diff review.
- [Lexer/tokenizer Linux build script rewritten with CRLF or missing a module] -> Keep LF line endings per `.gitattributes` and mirror the full console/filesystem/platform source list; verify Linux build/test on ext4 in QA and check line endings in diff review.
- [Lexer/tokenizer test logic accidentally changed while repairing entry points] -> Limit edits to `cli_main` -> `test_main` rename, new platform entry files, and build scripts; verify test assertions/cases unchanged via diff review and both suites print their existing pass messages.
- [Expanded scope masked by baseline expectations] -> QA must now treat `tests/lexer` and `tests/tokenizer` passing on both Windows and Linux as required (no longer accepted as pre-existing failures); baseline `6e23d7c` comparison remains only for classifying any other unexpected failure.

## Open Questions

None.
