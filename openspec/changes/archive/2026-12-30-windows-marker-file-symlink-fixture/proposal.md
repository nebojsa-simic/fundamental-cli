# Proposal

## Why

The Windows dependency-commands test helper `win_create_file_symlink` in `tests/dependency-commands/platform-windows-amd64.c` pre-resolves the caller-supplied relative link target with `win_full_from_utf8` (`GetFullPathNameW`), which resolves it against the test process cwd instead of the link's directory. The resulting file symlink fixture is dangling, so the marker file-link sub-case's target-resolution/`mismatch` assertion in `tests/dependency-commands/test.c` passes vacuously: `fun_package_marker_check` reports `mismatch` because the link is unreadable rather than because it is a reparse point pointing at a valid target with canonical specification bytes. The other file-link assertions (write refusal, remains-link, target bytes untouched) still exercise non-following behavior, but the fixture never proves the link resolves. Issue #16 (follow-up from #7, REVIEW-R3-01) tracks the defective fixture and the missing resolution assertion.

The explore spike (see thread `00-explore-addendum-01.md`) also proved that passing the relative target byte-for-byte unchanged is NOT sufficient on Windows when it contains forward slashes: `CreateSymbolicLinkW` succeeds with `../../marker-file-link/target-spec`, but `CreateFileW` fails with `ERROR_INVALID_NAME` (123). Normalizing every `/` to `\` while keeping the target relative (resolved by Windows from the link's directory) was spiked on the same Windows host, where the dependency-commands suite reported `Passed groups: 1`, `Total checks: 4716` (same-host pre-change baseline 4715 + 1), `Failed checks: 0`, and `All dependency-commands tests passed!`.

## What Changes

- Fix `win_create_file_symlink` in `tests/dependency-commands/platform-windows-amd64.c` so the caller-supplied target is converted with `win_wide_from_utf8` (not `win_full_from_utf8`), has every `L'/'` normalized to `L'\\'`, and is passed as a relative target to `CreateSymbolicLinkW` (resolved from the link's directory) instead of being expanded against the process cwd.
- Strengthen the marker file-link sub-case in `tests/dependency-commands/test.c` with the existing platform-agnostic `test_expect_file_bytes` helper so it asserts that `work/vendor/mflink/.fun-installed` resolves to the existing `work/marker-file-link/target-spec` with exact canonical specification bytes before asserting that marker check reports `mismatch` and marker write is refused without modifying the target bytes.
- No production marker or package code changes: `fun_package_arch_read_marker_file` and marker write already reject/fail on reparse points per the existing `dependency-install-marker` specification.

## Capabilities

No capability deltas: this is a test-only fixture fix and assertion strengthening, and no specification-level behavior changes. The existing `openspec/specs/dependency-install-marker/spec.md` requirement "Marker path handling supports long dependency names" (including "Marker file symlink or reparse point is not followed") remains the contract these tests verify. The change sets `skip_specs: true` in `.openspec.yaml` rather than inventing test-tooling requirements as product behavior.

### New Capabilities

None.

### Modified Capabilities

None.

## Impact

- `tests/dependency-commands/platform-windows-amd64.c` — `win_create_file_symlink` target conversion and separator normalization; `win_create_dir_symlink`, `win_create_junction`, and the Linux helper are unchanged.
- `tests/dependency-commands/test.c` — marker file-link sub-case resolution assertion in `test_marker_symlink_and_long_name`.
- No production source, header, or vendored fundamental changes; no build script changes; no documentation changes.
- QA gate owns the full Windows + Linux dependency-commands test matrix.

## Follow-up note (out of scope)

- The directory-link fixtures/helpers have a separate vacuous-coverage problem: shared dir-link fixtures pass cwd-relative targets to `test_platform_create_dir_link`, which are interpreted from the link's directory and are dangling on Linux and on the Windows unprivileged-symlink path (e.g. `test.c` `work/vendor/mlink/.fun-installed` -> `work/marker-link-target`, plus similar sub-cases), so those dir-link sub-cases also pass vacuously there. On Windows, the junction fallback (`win_create_junction`) expands the target via `win_full_from_utf8` against the test process cwd, so when that fallback is taken the fixture target is not dangling. This is outside issue #16's file-link scope and is recorded as a follow-up note (out of scope); no code changes are made here and no GitHub issue is created.
