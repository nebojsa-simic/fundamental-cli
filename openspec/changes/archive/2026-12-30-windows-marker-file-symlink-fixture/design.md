# Design

## Context

See `proposal.md` — Why. The marker file-link sub-case in `tests/dependency-commands/test.c` creates `work/vendor/mflink/.fun-installed` as a file symlink whose target is the relative path `../../marker-file-link/target-spec`, which resolves from the link's directory to `work/marker-file-link/target-spec` (the existing file containing the canonical specification bytes `file://../shared`).

On Linux, `test_platform_create_file_link` already passes the target unchanged to `symlink`. On Windows, `win_create_file_symlink` in `tests/dependency-commands/platform-windows-amd64.c` currently converts the target with `win_full_from_utf8`, which calls `GetFullPathNameW` and resolves the relative path against the test process cwd (`tests/dependency-commands`). The stored link target points outside the fixture (`<repo>/marker-file-link/target-spec`), so the link is dangling. The marker-check `mismatch` assertion still passes because the reparse point is rejected before reading, so that target-resolution/`mismatch` assertion is vacuous; the write-refusal, remains-link, and target-untouched assertions still exercise non-following behavior.

The explore spike addendum (`00-explore-addendum-01.md`) established that merely replacing `win_full_from_utf8` with `win_wide_from_utf8` (passing the relative target byte-for-byte unchanged) is not sufficient on Windows: `CreateSymbolicLinkW` succeeds with the forward-slash target `../../marker-file-link/target-spec`, but `CreateFileW` fails with `ERROR_INVALID_NAME` (123). Normalizing every `L'/'` to `L'\\'` on the relative target made the link open and read correctly; on the same Windows host the dependency-commands suite reported `Passed groups: 1`, `Total checks: 4716` (same-host pre-change baseline 4715 + 1), `Failed checks: 0`, and `All dependency-commands tests passed!`. The runner has no skipped counter and only prints failing checks, so acceptance relies on the check-count delta to prove the OK branch ran.

## Goals / Non-Goals

**Goals:**

- Make `win_create_file_symlink` convert the caller-supplied target with `win_wide_from_utf8`, normalize every `L'/'` to `L'\\'`, and pass the relative target to `CreateSymbolicLinkW` so Windows resolves it from the link's directory instead of pre-expanding against process cwd.
- Make the shared file-link sub-case prove the link actually resolves to an existing regular file with exact canonical specification bytes before asserting marker `mismatch` and write refusal.
- Keep the shared test source platform-agnostic, reusing the existing `test_expect_file_bytes` helper.

**Non-Goals:**

- Changing shipped marker or package code (`src/package/marker.c`, `arch/package/*`).
- Changing `win_create_dir_symlink`, `win_create_junction`, or the link-path helper (`win_ext_from_utf8`).
- Changing the Linux platform helper.
- Fixing the separate vacuous coverage of directory-link fixtures/helpers (`test_platform_create_dir_link` and the shared dir-link sub-cases passing cwd-relative targets, which are dangling on Linux and on the Windows unprivileged-symlink path; on Windows the `win_create_junction` fallback expands the target with `win_full_from_utf8` against cwd and is not dangling). That is recorded as a follow-up note (out of scope) outside issue #16's file-link scope; no code changes are made here and no GitHub issue is created.
- Full Windows/Linux test matrix execution (owned by the QA gate).

## Decisions

- **Normalize separators and keep the target relative** rather than passing the target unchanged or resolving it to an absolute path. Rationale: the addendum spike proved that a relative target with forward slashes is stored and reported by Windows but produces an unopenable link (`CreateFileW` fails with `ERROR_INVALID_NAME` 123), while the same relative target with `\` separators opens and reads correctly. Passing the link-dir-relative target with normalized separators keeps the fixture realistic and matches the Linux `symlink` behavior of storing a relative target that resolves from the link's directory. Alternative considered: resolving the target against the link path's parent directory to an absolute backslash path before `CreateSymbolicLinkW` (also acceptable per issue #16 and the addendum); rejected in favor of minimal normalization because it avoids introducing path-joining logic in the test helper.
- **Convert the target with `win_wide_from_utf8`**, not `win_ext_from_utf8` or `win_full_from_utf8`. Rationale: the link target needs no `\\?\` prefix or full-path expansion; `CreateSymbolicLinkW` accepts the normalized wide relative target string. This also keeps `win_full_from_utf8` unchanged for callers that actually need full paths (scratch directories, junction targets).
- **Assert resolution in the shared test with `test_expect_file_bytes`** against the canonical `spec` bytes immediately after a successful link creation, before the marker check. Rationale: `test_expect_file_bytes(path, data, size, label)` already wraps `test_platform_file_equals_bytes` with the `TEST_STATUS_OK && equal` check and prints the path as detail; it follows the symlink on both platforms (Windows `CreateFileW` without `FILE_FLAG_OPEN_REPARSE_POINT`; Linux `open`), so it proves the fixture is valid on both platforms. Alternative considered: calling `test_platform_file_equals_bytes` plus a manual conditional; rejected because it duplicates the existing helper. The existing assertions (marker check reports `mismatch`, write refused, target bytes unchanged via `test_expect_file_text`, link remains a reparse point) stay in place, now covering a valid link target.
- **No platform helper interface change.** The existing `test_platform_create_file_link(path, target)` signature already carries what is needed.

## Risks / Trade-offs

- [Symlink creation is skipped when Windows lacks privilege] -> The existing `TEST_STATUS_SKIP` branch remains (it contributes 1 passing check and the runner has no skipped counter), so a green suite alone does not prove the new assertion ran. Task acceptance verifies the runner's `Total checks: 4716` (same-host pre-change baseline 4715 + 1) against the OK branch, which now contributes 5 checks (new assertion + 4 existing) versus 1 for the skip branch; a skipped sub-case on the same host would report a lower check count than the OK-branch 4716.
- [Stored target semantics change] -> The old `win_full_from_utf8` stored an absolute target resolved against the test process cwd via `GetFullPathNameW` (lexically collapsing `.`/`..`); the new helper stores a relative target with `/` normalized to `\` and `..` segments preserved. `test_platform_create_file_link` has only one caller today (`tests/dependency-commands/test.c` marker file-link sub-case), and it passes a relative target; no absolute-target caller exists today. The change from absolute to relative is the intended fix.
- [Directory-link fixtures remain vacuous on Linux and the Windows symlink path] -> Recorded as a follow-up note (out of scope) outside issue #16 scope; cwd-relative dir-link targets are dangling on Linux and on the Windows unprivileged-symlink path, while the Windows `win_create_junction` fallback resolves via `win_full_from_utf8` against cwd and is not dangling. This change does not reopen or alter dir-link helpers, and `test.c`'s dir-link sub-cases continue to behave as before (including the Windows junction fallback).
- [Test-only change could hide a production defect] -> The strengthened assertion exercises the real marker check/write against a resolvable reparse point; the shipped marker behavior is already specified and unchanged.
