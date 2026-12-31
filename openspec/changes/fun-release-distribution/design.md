## Context

`fun` is built by two committed scripts (`build-windows-amd64.bat`, `build-linux-amd64.sh`) that already compile with `-Os`, run `strip --strip-unneeded` and emit `build/fun-windows-amd64.exe` / `build/fun-linux-amd64`. The repository has no tags, no CI, an unprotected `main` branch and all three merge strategies enabled. `cmd_version.c` hardcodes `v0.1.0` for both `fun` and the fundamental library; `fun.ini` holds `version = 0.1.0` and `vendor/fundamental/VERSION` is absent. History is squash-merged (`(#N)` suffixes).

## Goals / Non-Goals

**Goals:**
- Every commit merged into `main` is released automatically, one release per commit, without maintainer action
- Version bump derived from the PR branch name (`major/*`, `feature/*`, anything else)
- Windows amd64 + Linux amd64 binaries, smoke-tested before publishing, with `.sha256` checksums
- Install by copying a one-line `curl` command that saves the binary as `fun` / `fun.exe` in the current directory
- README instructions for humans and a copyable block for coding agents
- `fun.ini` as the single version source for `fun` and `vendor/fundamental/VERSION` for the fundamental version, both injected at build time by committed and generated scripts

**Non-Goals:**
- macOS and arm64 builds (revisit after fundamental is verified on macOS)
- Install scripts, PATH management, package managers (winget / brew / scoop)
- Binary signing / notarization, provenance attestation
- Self-update command (a future command would be `fun upgrade`; `fun update` already re-vendors fundamental)
- Nightly / pre-release channels, `CHANGELOG.md`, curated release notes

## Decisions

### Decision 1: One release per commit, triggered on push to `main`
**Rationale:** Releases track `main` exactly. Squash-only merging makes one PR equal one commit, so every release corresponds to exactly one PR and its notes are unambiguous.

Runs are serialized by a concurrency group. GitHub keeps only the newest pending run, and every run processes all commits released since the last tag, so queued or canceled runs lose nothing: with merges A, B, C close together, run 1 releases A and run 3 releases B and C.

**Alternatives considered:**
- Tag-triggered release: requires a human to choose and push a tag
- Batched releases (highest bump wins): releases lag behind `main` and notes mix several PRs

### Decision 2: Branch-name driven version bumps
**Rationale:** The bump is visible in the PR before merge and needs no commit-message convention, which this repository does not follow.

Rule, applied to the head branch of the PR that produced the commit (resolved via `commits/{sha}/pulls` -> `head.ref`):
- `major/*` -> major
- `feature/*` -> minor
- anything else (unrecognized prefixes, or a commit with no associated PR) -> patch

First release: with no previous tag the base is `0.0.0`, so a `feature/*` PR yields `v0.1.0`.

### Decision 3: Each release is a version commit; `main` is updated fast-forward-only
**Rationale:** `fun.ini` is the version source for builds, so the tree a release is built from must carry the new version, and `fun.ini` on `main` must equal the latest tag. Both hold without rewriting history when the version change lives in its own commit:

1. For each released commit the workflow creates a version commit on top of it - `fun.ini` set to the new version, message `Release vX.Y.Z [skip release]` - builds from that tree and tags that commit `vX.Y.Z`.
2. After publishing, if the released commit is the current tip of `main`, the version commit is pushed to `main` with a fast-forward-only push. If the push is rejected because `main` moved on, the workflow skips it and continues; the next run retries for the newest release.
3. Version commits are never rebased or force-pushed. A commit that is no longer the tip keeps its version commit on its tag only.

With several merges close together this yields one release per commit in order and a single `Release vX.Y.Z` commit on `main` per run (for the newest release) - for merges A, B, C, `main` ends at `A, B, C, Release v0.3.0`.

**Alternatives considered:**
- Push a bump commit to the tip of `main` for every release: rejected as non-fast-forward whenever `main` moved during the build, and rebasing it would tag a tree that does not match the published binary
- PR authors bump `fun.ini` by hand: error-prone and duplicative
- Derive the version only from tags and leave `fun.ini` stale: contradicts the single-source decision

Consequence: `main` is protected (PRs required) with a ruleset bypass for `github-actions[bot]` only. Its fast-forward push of the version commit is the single sanctioned direct push.

### Decision 4: Reuse the committed build scripts with `-Os`
**Rationale:** They already produce correctly named, stripped `-Os` binaries; CI runs the same scripts developers run. There is no separate release build configuration.

### Decision 5: Raw `curl` one-liners that save the binary as `fun`
**Rationale:** Zero dependencies beyond `curl` (ships with Windows 10+ and every Linux distribution), no install script to maintain or audit, and the user runs `./fun` from the directory they chose. GitHub's `releases/latest/download/<asset>` redirect removes the need to know the version; the tagged URL form pins a version.

**Alternatives considered:**
- `install.sh` / `install.ps1` with pinning and enforced checksum verification: more surface area than the MVP needs

### Decision 6: Release notes from the merged PR
**Rationale:** One release per commit means one PR per release. Notes contain the PR title, number and link. A `major/*` PR adds a "Breaking changes" section; no other breaking-change marker exists.

### Decision 7: Smoke tests gate publishing
**Rationale:** A release that cannot scaffold and build a project is worse than no release. The existing `smoke-test-windows-amd64.bat` / `smoke-test-linux-amd64.sh` run against the freshly built binary; on failure no tag or release is created.

### Decision 8: Release build matrix in `.github/workflows/release.yml`
**Rationale:** The same two-runner matrix serves both `push` and `pull_request` events: pull requests get pre-merge signal, and later release automation (task groups 2 and 4) consumes the uploaded workflow artifacts.

Workflow shape for task group 3:
- File `.github/workflows/release.yml`, `name: Release`; triggers `push` branches `[main]` and `pull_request` branches `[main]`; top-level `permissions: contents: read`.
- One `build` job with matrix include entries `{ os: windows-latest, artifact: fun-windows-amd64.exe }` and `{ os: ubuntu-latest, artifact: fun-linux-amd64 }`, `fail-fast: false`, and `timeout-minutes: 30` so a hung build or smoke test cannot occupy a runner for the 360-minute default.
- Steps per runner: `actions/checkout@v4`; on Linux, `bash .github/scripts/check-release-workflow.sh` validates the workflow invariants automatically in CI (triggers target `main` on push/pull_request, top-level read-only permissions, single `build` job with `fail-fast: false` and both matrix entries, `timeout-minutes`, separate unconditional gcc/strip checks, Windows save/provision/smoke/restore ordering and OS guards, upload-artifact v4 names/paths/`if-no-files-found: error`/no `if:` or `continue-on-error` override, and no tag/release/publish/commit-push steps); separate toolchain check steps `gcc --version` and `strip --version` (one step per tool so a missing `gcc` cannot be masked by a succeeding `strip`); build with the committed script unchanged (`cmd /c build-windows-amd64.bat` on Windows, `./build-linux-amd64.sh` on Linux).
- Windows smoke test: before running the smoke test save `build/fun-windows-amd64.exe` (the committed-script build output) to `$env:RUNNER_TEMP\fun-windows-amd64.exe`; copy the saved binary to repo-root `fun.exe`; copy `vendor/fundamental` to sibling `../fundamental`; run `cmd /c smoke-test-windows-amd64.bat`; then restore the saved binary to `build/fun-windows-amd64.exe` before artifact upload. The smoke test's `fun.exe build` in the repo root overwrites both `build-windows-amd64.bat` and `build/fun-windows-amd64.exe` with generated/regenerated outputs, so uploading without restoring would not be a committed-script binary.
- Linux smoke test: run `./smoke-test-linux-amd64.sh` directly; it uses `vendor/fundamental` directly and re-runs the committed `./build-linux-amd64.sh` unchanged, so `build/fun-linux-amd64` is a committed-script binary for upload.
- Upload: `actions/upload-artifact@v4` with `name: ${{ matrix.artifact }}`, `path: build/${{ matrix.artifact }}`, `if-no-files-found: error`, and no `if: always()`/`if: failure()` or other `if:` override (runs only on default success, so a failing smoke test skips upload). For a single-file path the file is placed at the artifact root under its asset filename (`fun-windows-amd64.exe` / `fun-linux-amd64`), not under a `build/` directory.
- Artifacts are uploaded on both push and pull request runs. This group adds no tag, commit-push, GitHub Release or publish steps; those come from task groups 2 (`automatic-release`) and 4 (`github-releases`).

## Risks / Trade-offs

**[Bot pushes directly to `main`]** -> Mitigation: bypass limited to `github-actions[bot]`; the push is fast-forward-only and carries a commit that touches `fun.ini` only and carries `[skip release]`; a rejected push is skipped, never forced

**[A merged commit fails its build or smoke test]** -> Mitigation: it gets no tag; the run continues with the next commits and finishes as failed, listing the unreleased commits. Once a later commit is released, the skipped one is never released on its own (its changes ship inside that later release), so versions stay monotonic and `latest` always points at the newest commit

**[Release workflow fails mid-way]** -> Mitigation: the release step is idempotent - commits that already have a tag are skipped, and a tag without a published release is re-published on re-run

**[Merged PR breaks the build]** -> Mitigation: the build + smoke-test job also runs on `pull_request`, so breakage is caught before merge; if it still slips through, a fix PR produces the next release

**[`-Os` instead of `-O2`/`-O3` performance]** -> Accepted: binary size and the existing build configuration are preferred

**[No signing]** -> Mitigation: `.sha256` assets and an optional verification step in the README

**[`latest` redirect always points to the newest release]** -> Accepted: the pinned, tagged URL form is documented

## Migration Plan

1. Merge the version-injection PR, then the workflow PR (once the workflow exists, every `feature/*` merge releases a version)
2. Enable squash-only merges and protect `main` (PR required, bypass for `github-actions[bot]`)
3. The first release (`v0.1.0`, base `0.0.0` + minor) is created automatically by the merge that adds the workflow
4. Follow the README instructions on a clean Windows machine and a clean Linux container to verify

## Open Questions

- None blocking. Signing, macOS/arm64 targets and `fun upgrade` are deferred follow-ups.
