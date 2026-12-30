# Proposal

## Why

Issue #9 (Acceptance testing: dependency manifest coverage) requires end-to-end evidence that the dependency manifest feature works as specified, not just isolated unit coverage. The existing suites cover most specification, manifest, and individual installer scenarios, but several acceptance gaps remain: no published known-answer SHA-256 vector anchors the digest tests, no offline acceptance test runs a real digest mismatch through `add`/`install` and proves the manifest and an existing vendor tree are byte-identical afterwards, no test installs all three source kinds together and builds, no test proves a GitHub-only project installs and builds with git unavailable, and the offline CLI scripts lack CRLF, line-numbered invalid-value, legacy `local`, spaced-path, and failure-preservation checks.

## What Changes

- Add published SHA-256 known-answer vector coverage (FIPS 180-4 vectors including empty, `"abc"`, and a multi-block message) to the GitHub archive digest suite so the digest helper used by installer tests is anchored to published values instead of only self-consistent.
- Add a new offline end-to-end acceptance suite that drives the real dependency orchestration with real `_at` installers: injected GitHub HTTP transport, real local git fixture, and real file copy.
  - A real digest mismatch through both `add` and `install` fails with the expected diagnostic and leaves the manifest and the complete existing vendor tree byte-identical.
  - A mixed manifest containing GitHub, local `git+file`, and file sources installs successfully and then builds (real build generation includes every installed vendor include path while leaving the manifest and markers unchanged).
  - A GitHub-only manifest installs and builds with git unavailable/unusable in the environment.
  - Spaces in file and git paths and URLs work through acceptance-level orchestration and build generation.
- Extend both offline CLI command scripts (`tests/dependency-commands/cli-windows-amd64.bat` and `cli-linux-amd64.sh`) with mirrored acceptance cases for CRLF manifests, line-numbered invalid dependency values, legacy bare `local` rejection, spaces in file paths, and failure paths that preserve manifest and vendor state.
- No production behavior changes are intended. If a new acceptance case exposes a defect, fix only the minimal production path required by the existing specifications and add the regression assertion.

## Capabilities

No capability deltas: this is a test-only coverage change and no specification-level behavior changes. The existing `openspec/specs/` requirements for dependency specification, manifest, installers, commands, marker, and build remain the contract these tests verify. The change sets `skip_specs: true` in `.openspec.yaml` rather than inventing test-tooling requirements as product behavior.

### New Capabilities

None.

### Modified Capabilities

None.

## Impact

- `tests/github-dependency-archive/test.c` — published SHA-256 known-answer vector group.
- New `tests/dependency-acceptance/` suite (`test.c`, `platform.h`, platform implementation files, build scripts) with explicit source lists and platform helpers.
- `tests/dependency-commands/cli-windows-amd64.bat` and `tests/dependency-commands/cli-linux-amd64.sh` — extended offline CLI acceptance cases.
- No vendored fundamental changes, no new INI/JSON parsers, no new dependency features, no documentation update (#8), and no required live-network tests.
- QA gate owns the full Windows + Linux test matrix and runs both existing smoke tests if acceptance exposes a defect requiring production code changes.
