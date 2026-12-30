# Proposal

## Why

Issue #14 (follow-up nit REVIEW-R3-01 from #4 review) points out that `fun_package_install_file_at()` in `src/package/copy.c` carries its own inline `.fun-stage-<hash>-<n>` candidate loop parallel to the shared `fun_package_create_staging()` helper used by the GitHub and git installers. Two copies of candidate enumeration, validation, kind checking, and retry policy can drift; deduplicating removes that maintenance hazard without changing any observable behavior.

During round-01 QA, `tests/lexer` and `tests/tokenizer` were found failing to build on both Windows and Linux against the current vendored fundamental library (reproduced at base commit `6e23d7c`). These suites and their build scripts predate the current vendored fundamental startup/file/console/filesystem/platform layout and were missed by QA in the earlier change that re-vendored fundamental. The user expanded this change's scope to repair those two suites' build/test failures here.

## What Changes

- Add an internal shared staging-candidate selection helper in `src/package/copy.c` (declared in `src/package/copy_internal.h`) that owns enumeration of `.fun-stage-<hash>-<n>` candidates `0..63`, candidate path composition, validation, entry-kind checking, and dispatch to a per-installer populate callback for each missing candidate. The callback returns success (candidate accepted), `DESTINATION_EXISTS` (retry next candidate), or any other error (stop and propagate).
- Refactor `fun_package_create_staging()` to delegate to the shared helper with an exclusive-create populator (`create_directory`, `DESTINATION_EXISTS` retries, other creation failures mapped to I/O), preserving its signature and exact GitHub/git behavior.
- Refactor `fun_package_install_file_at()` to replace its inline staging loop with the shared helper and a copy-tree populator that preserves the existing copy-into-candidate, `DESTINATION_EXISTS` retry, `remove_tree` cleanup-on-copy-error, staging error propagation, and `fun_package_cleanup_vendor` precedence. The only internal ops call-sequence difference is the shared helper's additional pure `validate_path(candidate)` before candidate `entry_kind` (candidate paths are already prevalidated before mutation, and `copy_tree_with_ops` also validates the candidate), which changes no observable behavior or error code.
- No behavior change to `file://` installation, staging/backup candidate names, rollback/swap logic, manifest handling, error codes, or GitHub/git error mapping. No test changes are expected for the staging deduplication.
- Fix the pre-existing `tests/lexer` and `tests/tokenizer` build/test failures without changing their test logic or assertions:
  - Rename the test entry point in `tests/lexer/test.c` and `tests/tokenizer/test_tokenizer.c` from `int cli_main(void)` to `int test_main(void)`.
  - Add per-platform entry files `platform-windows-amd64.c` (defines `int cli_main(int argc, const char **argv)` ignoring args and returning `test_main()`) and `platform-linux-amd64.c` (defines `int main(void)` returning `test_main()`) for both suites, matching existing test platform-file conventions.
  - Update both Windows build scripts to the current freestanding startup (`-nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables -e mainCRTStartup -mconsole`; remove `-mno-stack-arg-probe` and `%VENDOR%\src\startup\startup.c`; keep `arch/startup/windows-amd64/windows.c`), add `platform-windows-amd64.c`, and link `arch/file/windows-amd64/fileHandle.c` after `fileWriteRing.c`.
  - Update both Linux build scripts (hosted gcc) to add `platform-linux-amd64.c`, `arch/file/linux-amd64/fileHandle.c`, and the console/filesystem/platform sources mirroring the Windows suite source lists, preserving LF line endings.

## Capabilities

No capability deltas: the staging helper change is a pure behavior-preserving refactor of internal candidate selection, and the expanded slice repairs only lexer/tokenizer test harness entry points and build scripts with no product behavior change. The existing `openspec/specs/` requirements for file dependency copy, GitHub archives, and git installs (staging/backup naming, staged installation, failure rollback and cleanup, error reporting) remain the contract. The change keeps `skip_specs: true` in `.openspec.yaml` rather than inventing requirements for an internal helper or test-harness build plumbing.

### New Capabilities

None.

### Modified Capabilities

None.

## Impact

- `src/package/copy.c` — add shared helper, delegate `fun_package_create_staging()` and `fun_package_install_file_at()` to it.
- `src/package/copy_internal.h` — declare the internal helper (and its callback type).
- No changes to `src/package/github.c` or `src/package/git.c` (both keep calling `fun_package_create_staging()` unchanged).
- No changes to staging/backup naming, swap/backup loops, manifests, package/CLI tests, or `vendor/fundamental/`.
- `tests/lexer/test.c`, `tests/tokenizer/test_tokenizer.c` — entry point renamed from `cli_main` to `test_main`; assertions and test cases unchanged.
- New platform entry files: `tests/lexer/platform-windows-amd64.c`, `tests/lexer/platform-linux-amd64.c`, `tests/tokenizer/platform-windows-amd64.c`, `tests/tokenizer/platform-linux-amd64.c`.
- `tests/lexer/build-windows-amd64.bat`, `tests/lexer/build-linux-amd64.sh`, `tests/tokenizer/build-windows-amd64.bat`, `tests/tokenizer/build-linux-amd64.sh` — updated startup/source lists and platform entry files; Linux scripts keep LF endings.
- QA gate owns full Windows + Linux matrix verification, now including `tests/lexer` and `tests/tokenizer` passing on both platforms (no longer accepted as pre-existing failures), with Linux filesystem-semantics suites run on ext4/tmpfs rather than `/mnt/c` 9p.
