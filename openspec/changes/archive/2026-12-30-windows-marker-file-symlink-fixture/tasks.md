# Tasks

## 1. Windows file-symlink fixture helper

- [x] 1.1 In `tests/dependency-commands/platform-windows-amd64.c`, update `win_create_file_symlink` so the caller-supplied target is converted with `win_wide_from_utf8` (not `win_full_from_utf8`), every `L'/'` in the wide target is normalized to `L'\\'`, and the resulting relative target is passed to `CreateSymbolicLinkW` (keeping it relative so Windows resolves it from the link's directory), preserving the existing `SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE` attempt, `ERROR_INVALID_PARAMETER` fallback, and `ERROR_PRIVILEGE_NOT_HELD` skip result. Verify the focused suite builds on Windows by running `cmd /c build-windows-amd64.bat` from `tests\dependency-commands` (the test build script `tests\dependency-commands\build-windows-amd64.bat`, not the root CLI build script).

## 2. Strengthen marker file-link assertion

- [x] 2.1 In `tests/dependency-commands/test.c` (`test_marker_symlink_and_long_name`, marker file-link sub-case), after a successful `test_platform_create_file_link`, add `test_expect_file_bytes("work/vendor/mflink/.fun-installed", spec, spec_length, "file-linked marker link resolves to target")` before the existing marker `mismatch` / write-refusal / unchanged-target / remains-link checks. Verify on Windows (affected platform) by running `cmd /c build-windows-amd64.bat` then `test.exe` from `tests\dependency-commands`: the runner output must report `Passed groups: 1`, `Total checks: 4716` (same-host pre-change baseline 4715 + 1), `Failed checks: 0`, and `All dependency-commands tests passed!`, proving the new assertion executed on the `TEST_STATUS_OK` link-creation branch rather than the skip branch (the runner has no skipped counter and only prints failing checks; the OK branch contributes 5 checks for this sub-case versus 1 for the skip branch, so a skipped sub-case on the same host would report a lower check count than the OK-branch 4716). The Linux platform helper is unchanged, but the shared `test.c` addition applies on both platforms (so the Linux check count also rises by one when the OK branch runs); full Windows + Linux execution is owned by the QA gate.

## 3. Scope and formatting review

- [x] 3.1 Review the final diff to confirm only `tests/dependency-commands/platform-windows-amd64.c` and `tests/dependency-commands/test.c` changed, no shipped marker/package code or `vendor/fundamental/` files changed, the Linux platform helper is unchanged, and modified C files follow the repo formatting (`.clang-format`). Verify the focused `tests/dependency-commands` test build script (`tests\dependency-commands\build-windows-amd64.bat`, run from `tests\dependency-commands`) compiles the suite on Windows after formatting.

## Workflow follow-up

- QA gate expectation: run the full Windows and Linux dependency-commands suites (and the repository test matrix per the QA gate) against the final change.
- Follow-up note (out of scope, not part of this change): directory-link fixtures/helpers (`test_platform_create_dir_link` and cwd-relative dir-link targets in `test.c`) have a vacuous-coverage problem of their own; no GitHub issue is created here, and it remains separate from issue #16.
- Archive this change after spec review, implementation review, QA, and security review gates pass.
