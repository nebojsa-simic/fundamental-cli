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
**Rationale:** Releases track `main` exactly. Squash-only merging makes one PR equal one commit, and planning only mainline first-parent commits means a merged PR branch with several commits contributes one release for its merge/squash commit rather than one per branch commit; every release corresponds to exactly one PR and its notes are unambiguous.

Runs are serialized by a concurrency group with in-progress cancellation disabled. GitHub keeps only the newest pending run, and every run plans all mainline commits (first-parent history) since the highest SemVer `vX.Y.Z` tag, so queued, superseded or canceled-pending runs lose nothing: with merges A, B, C close together, run 1 releases A and the next run releases B and C.

**Alternatives considered:**
- Tag-triggered release: requires a human to choose and push a tag
- Batched releases (highest bump wins): releases lag behind `main` and notes mix several PRs

### Decision 2: Branch-name driven version bumps
**Rationale:** The bump is visible in the PR before merge and needs no commit-message convention, which this repository does not follow.

Rule, applied to the head branch of the PR that produced the commit (resolved via `commits/{sha}/pulls` -> `head.ref`):
- `major/*` -> major
- `feature/*` -> minor
- anything else (unrecognized prefixes, or a commit with no associated PR) -> patch

Tag selection: both the candidate boundary and the version base use the highest SemVer `vX.Y.Z` tag (sorted by SemVer, including a tag whose version commit is dangling off the current `main` tip; malformed `v*` tags are ignored). With no previous tag the base is `0.0.0`, so a `feature/*` PR yields `v0.1.0`.

Candidate enumeration: plan lists only mainline first-parent commits with `git rev-list --first-parent --reverse <boundary>..HEAD` for both the tagged-boundary and first-push-boundary ranges (or HEAD only when no boundary exists), so commits inside a merged PR branch are never planned as separate releases; one mainline merge/squash commit yields one release.

First-release candidates: when no `vX.Y.Z` tag exists, only mainline commits introduced by the triggering push are candidates (`github.event.before..HEAD`, or HEAD only when `before` is unavailable or not an ancestor of HEAD), so historical commits are not released as part of the first release.

Pull request lookup: plan resolves each commit's merged PR via `commits/{sha}/pulls` and records `head.ref`, PR number, title and `html_url` for later release notes (#21). An empty result means no PR: empty branch, null PR metadata and a patch bump; a failed `gh api` call fails the plan job rather than guessing a version.

### Decision 3: Each release is a version commit; `main` is updated fast-forward-only
**Rationale:** `fun.ini` is the version source for builds, so the tree a release is built from must carry the new version, and `fun.ini` on `main` must equal the highest SemVer `vX.Y.Z` tag. Both hold without rewriting history when the version change lives in its own commit:

1. For each planned release the build job checks out the released commit and applies a deterministic `fun.ini` version rewrite (`version = X.Y.Z`) through a shared helper before running the unchanged committed build script and smoke test on both runners. Finalize creates the version commit on top of the released commit with git plumbing only (`git hash-object` for the rewritten blob, `git ls-tree` + `git mktree`, `git commit-tree <tree> -p <released-sha>`), message `Release vX.Y.Z [skip release]`, using the same rewrite bytes so the tree the binaries were built from is identical to the tagged tree and configuring the bot identity (`github-actions[bot]` / `41898282+github-actions[bot]@users.noreply.github.com`); the lightweight tag `vX.Y.Z` points at that commit.
2. After both platform artifacts for the release are verified in the current run (recovery contract in Decision 11), the tag is pushed. If the released commit is the current remote tip of `main`, the version commit is pushed to `main` with a fast-forward-only, non-force push; in a multi-release run only the newest release's version commit reaches `main`, while earlier successful releases keep their version commits reachable through their tags. If `main` moved or the push is rejected, the workflow skips it and continues; the next run retries for the newest release.
3. Version commits are never rebased or force-pushed. A commit that is no longer the tip keeps its version commit on its tag only. Re-runs reuse an existing `vX.Y.Z` tag/version commit rather than creating another version; a dangling tag whose parent is the current remote `main` tip retries the fast-forward `main` update.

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
**Rationale:** A release that cannot scaffold and build a project is worse than no release. The existing `smoke-test-windows-amd64.bat` / `smoke-test-linux-amd64.sh` run against the freshly built binary; on failure no tag, version commit or release is created.

### Decision 8: Release workflow jobs `plan` -> `build` -> `finalize` with a dynamic matrix
**Rationale:** One workflow serves both `push` (automatic releases) and `pull_request` (pre-merge signal). Splitting planning (history/API reads), building (matrix), and finalizing (tags/main writes) confines write credentials to the finalizing job and lets finalizing run after a partial build failure so later commits still release.

Workflow shape:
- File `.github/workflows/release.yml`, `name: Release`; triggers `push` branches `[main]` and `pull_request` branches `[main]`; top-level `permissions: contents: read` and top-level `concurrency: { group: release-${{ github.ref }}, cancel-in-progress: false }`.
- `plan` job (ubuntu-latest, timeout-minutes, permissions in Decision 9): `actions/checkout@v4` with full history and tags; runs `.github/scripts/release-plan.sh` with step env `GH_TOKEN: ${{ github.token }}` (`gh` is not pre-authenticated on runners), which enumerates mainline first-parent commits and fails closed with no outputs when planned fresh releases multiplied by two platform jobs would exceed GitHub Actions' 256-job matrix limit (`MAX_MATRIX_JOBS=256`); writes job outputs `count` (number of `releases` entries), `build_count` (number of `matrix.include` entries), `matrix` (JSON for the build job) and `releases` (JSON array for finalize).
  - `matrix` schema: `{ "include": [ ... ] }`. Pull request entries (one per platform) carry `{ "commit": "<github.sha>", "version": "", "release": false, "os": "windows-latest"|"ubuntu-latest", "asset": "fun-windows-amd64.exe"|"fun-linux-amd64", "artifact": "fun-windows-amd64.exe"|"fun-linux-amd64" }`. `github.sha` on `pull_request` is the synthetic PR merge commit (`refs/pull/N/merge`), matching baseline `actions/checkout@v4` behavior; PR events do no PR branch lookup. Release entries (one per planned release per platform) carry `{ "commit": "<released-sha>", "version": "X.Y.Z", "release": true, "os": ..., "asset": ..., "artifact": "vX.Y.Z-fun-windows-amd64.exe"|"vX.Y.Z-fun-linux-amd64" }`; the version-qualified artifact names prevent collisions in `upload-artifact@v4` when one run builds several releases. For a skip-only or retry-only push with no build entries, `matrix` is still emitted as valid JSON `{ "include": [] }` with `build_count` 0, so `fromJson(needs.plan.outputs.matrix)` parses and the build job's `build_count != '0'` guard skips it.
  - `releases` schema: JSON array of entries, each with `{ "retry": boolean, "commit": "<released-sha>", "version": "X.Y.Z", "tag": "vX.Y.Z", "branch": "<PR head.ref or empty>", "pr_number": <number or null>, "pr_title": "<title or null>", "pr_url": "<html_url or null>", "artifacts": { "windows": "vX.Y.Z-fun-windows-amd64.exe", "linux": "vX.Y.Z-fun-linux-amd64" } }`. Fresh planned releases have `"retry": false` and never carry a version-commit field because plan runs before finalize creates that commit. Dangling-tag retry entries have `"retry": true` plus `"tag_commit": "<existing version commit SHA>"` (the tag's target from the fetched tags); `commit` is that version commit's parent (the released commit). On `pull_request`, `releases` is `[]` and `count` is 0. On `push`, dangling-tag retry entries are emitted only when the existing tag's version commit is not on remote `main` and its parent equals the current remote `main` tip, and they produce no build matrix entries.
- `build` job display name: `name: ${{ matrix.release && format('Build v{0} ({1})', matrix.version, matrix.os) || format('Build ({0})', matrix.os) }}` so PR runs keep the stable required check names `Build (windows-latest)` / `Build (ubuntu-latest)` and release runs get unique `Build vX.Y.Z (windows-latest)` / `Build vX.Y.Z (ubuntu-latest)` names.
- `build` job (needs `plan`, `if: needs.plan.outputs.build_count != '0'`, `strategy.fail-fast: false`, dynamic `matrix: ${{ fromJson(needs.plan.outputs.matrix) }}`, `timeout-minutes: 30`): `actions/checkout@v4` with `ref: ${{ matrix.commit }}` (PR runs check out `github.sha`, the PR merge commit); on Linux `bash .github/scripts/check-release-workflow.sh`; separate unconditional `gcc --version` / `strip --version` checks; for release entries only (`if: matrix.release`, `shell: bash` because `windows-latest` defaults to PowerShell) run `bash .github/scripts/set-fun-ini-version.sh fun.ini "${{ matrix.version }}"` before the committed build script unchanged (`cmd /c build-windows-amd64.bat` on Windows, `./build-linux-amd64.sh` on Linux); Windows save/provision/smoke/restore and Linux smoke steps unchanged; `actions/upload-artifact@v4` with `name: ${{ matrix.artifact }}`, `path: build/${{ matrix.asset }}`, `overwrite: true`, `if-no-files-found: error`, no `if:` override, and no `continue-on-error`.
- `finalize` job (needs `[plan, build]`, `if: always() && github.event_name == 'push' && needs.plan.result == 'success' && needs.plan.outputs.count != '0'`, `timeout-minutes`, permissions in Decision 9, full-history/tags checkout): runs `.github/scripts/release-finalize.sh` with step env `GH_TOKEN: ${{ github.token }}`, which checks existing tags and coverage first, verifies workflow-run artifacts only for uncovered untagged fresh entries, creates/reuses version commits and tags, pushes tags, updates `main` fast-forward-only, handles retry-only entries without checking artifacts, and exits non-zero listing unreleased commits.
- `.github/scripts/check-release-workflow.sh` is extended to validate these invariants while keeping the slice-3 build/smoke/upload assertions (steps ordering, OS guards, committed build/smoke commands, artifact upload default success gate): allowed top-level keys including `concurrency`, triggers still `push`/`pull_request` to `main` only, top-level read-only permissions, `cancel-in-progress: false`, exactly the `plan`/`build`/`finalize` jobs with required `needs`/conditions, exact per-job `permissions` blocks from Decision 9, dynamic matrix with `fail-fast: false`, the build job `name` expression above, artifact name/path mapping, `overwrite: true` on the upload step, `GH_TOKEN: ${{ github.token }}` env on the plan and finalize script steps, checkout ref `matrix.commit`, version rewrite step guarded `if: matrix.release`, with `shell: bash` and running `bash .github/scripts/set-fun-ini-version.sh fun.ini "${{ matrix.version }}"` before build, and no direct `git tag`/`git push`/`git commit`/`gh release`/release-upload/force-push tokens in the workflow YAML. The script stays self-contained (bash/grep/sed/awk) and runnable locally against mutated copies of the workflow. Release logic lives in bash scripts invoked by the workflow so local git repositories plus a stub `gh` can exercise it and assert the plan JSON schemas above.

### Decision 9: Least-privilege permissions and concurrency
**Rationale:** Only finalization needs to write repository contents; API calls in read-only stages need only read scopes, and serializing by ref prevents overlapping releases and non-fast-forward races while never canceling an in-progress run.

- Top-level `permissions: contents: read`.
- `plan`: `permissions: contents: read, pull-requests: read` (checkout plus `commits/{sha}/pulls` PR branch/metadata lookup). Exact scopes are asserted by `check-release-workflow.sh`.
- `build`: no job-level `permissions` override; inherits the top-level `contents: read` only.
- `finalize`: `permissions: contents: write, actions: read` (the only job with `contents: write`; `actions: read` lets it list the current run's artifacts through the REST API).
- Top-level concurrency `group: release-${{ github.ref }}`, `cancel-in-progress: false`: a pending run may be superseded, but an in-progress release completes; because every run plans from the highest SemVer `vX.Y.Z` tag, the next run covers all commits left unreleased.
- `gh` authentication: the `plan` and `finalize` steps that invoke `gh api` set `env: GH_TOKEN: ${{ github.token }}` (`GITHUB_TOKEN` is not an ambient variable and `gh` is not pre-authenticated on runners); the job's scoped token is exposed only to those steps, and `check-release-workflow.sh` asserts this env mapping.

**Alternatives considered:** Default/write-all token permissions or top-level `contents: write` (rejected: over-broad; build runs untrusted merged code); allowing cancellation of in-progress runs (rejected: could interrupt mid-tag/main-update state, though idempotent retry would recover).

### Decision 10: Version sequencing over all planned candidates
**Rationale:** Computing all versions before any build keeps tags monotonic and makes re-runs reproducible without stored state: versions are derived only from existing tags, PR branch names, and commit order.

- Base and boundary: highest SemVer `vX.Y.Z` tag (including a dangling tag; malformed `v*` tags ignored) or `0.0.0`; candidates from that tag's `vX.Y.Z` boundary are listed oldest to newest via mainline first-parent history (`git rev-list --first-parent --reverse <boundary>..HEAD`), excluding `[skip release]` and already-tagged commits (see Decision 2 for first-release boundary and PR lookup); merged PR branch commits are not individually released.
- Versions are assigned sequentially across all planned candidates oldest to newest; a candidate whose build later fails keeps its planned increment in the sequence, so later candidates keep the versions planned in that run.
- On re-run, the highest SemVer `vX.Y.Z` tag (or lack of one) yields the same versions for the remaining untagged candidates; skipped commits do not consume a version, and once a later commit is tagged the earlier skipped commit falls inside that tag's history and is never released on its own.
- Matrix cap: the plan fails closed with non-zero exit and no emitted outputs when planned fresh releases multiplied by two platform build legs would exceed GitHub Actions' 256-job matrix limit (`MAX_MATRIX_JOBS=256`, i.e. at most 128 fresh releases); covered, skipped and retry-only entries emit no matrix entries and do not count toward the cap.

### Decision 11: Idempotent finalization, dangling tag retry and re-run semantics
**Rationale:** A failure between tag creation and `main` update must be recoverable without duplicating versions, and artifacts must behave consistently across re-run attempts of the same workflow run.

- Artifact semantics: workflow artifacts are scoped to the workflow run (`GITHUB_RUN_ID` is constant across attempts of the run), so artifacts uploaded by any attempt remain visible to finalize and artifacts from a different workflow run are never visible. `actions/upload-artifact@v4` uses `overwrite: true` so a re-run attempt can re-upload the same artifact name without a 409 conflict. Finalize lists the run's artifacts via `gh api --paginate repos/{owner}/{repo}/actions/runs/{GITHUB_RUN_ID}/artifacts` (with `actions: read`) regardless of which attempt produced them; artifacts from other runs are never seen. Retry-only dangling-tag entries (`retry: true`) never require or check artifacts.
- Fresh-entry processing order: finalize processes each fresh entry as follows. (1) Existing matching tag first: if an existing local/remote `vX.Y.Z` tag points at a version commit whose parent is the released commit, reuse that version commit and skip artifact verification entirely (so re-running finalization alone or a failed-jobs re-run after tag creation retries the `main` update even when artifacts are absent/expired); if the tag exists pointing elsewhere, never move, delete or replace it, create no duplicate version commit/tag, record the commit as failed/unreleased, and exit non-zero. (2) Coverage guard for untagged fresh entries: if no matching tag exists but a higher SemVer `vX.Y.Z` tag exists or the released commit is an ancestor of a higher tag's version commit, the commit is already covered by a later release; skip the stale entry as covered (no tag, version bump, version commit or `main` push; not counted in the unreleased list or reported as a build failure, so it does not make the run fail). This prevents a failed-jobs re-run with stale plan outputs from tagging an earlier failed commit after a later commit was released; an all-jobs re-run instead re-runs plan from the highest tag and does not plan covered commits at all. (3) Artifact check for untagged uncovered fresh entries: verify both platform artifacts for that version exist in the current workflow run; missing artifacts mark the entry unreleased (no version commit/tag, no `main` push, moves nothing, continue with later entries, exit non-zero listing unreleased commits); present artifacts create the version commit via git plumbing, create and non-force push the tag, and fast-forward `main` when the released commit is the remote tip. Both "Re-run all jobs" and "Re-run failed jobs" work for a run whose build artifacts exist, and re-running finalize alone is idempotent via step (1).
- Dangling tag retry: plan emits `releases` entries with `retry: true` only when an existing tag's version commit is not on remote `main` and its parent equals the current remote `main` tip (from `git ls-remote origin refs/heads/main`), and emits no matrix entries for them. Finalize rechecks the remote `main` tip and retries the fast-forward-only push of the existing version commit only when its parent is still the tip, skipping on a plan-to-finalize race where `main` moved and preserving the existing tag and version commit. In a retry-only plan `count > 0` and `build_count == 0`, so the build job is skipped by `build_count != '0'` while finalize still runs because `count != '0'`.
- Extension point for task group 4 (#21): finalize does not create GitHub Releases or upload release assets yet (`gh release`/release-upload tokens stay rejected by validation) and no pre-designed publication hook interface exists. Plan's `releases` entries already carry the data release notes/assets need (version, tag, released commit, PR branch/number/title/url, platform artifact names; retry entries also carry `tag_commit`). #21 will extend `release-finalize.sh` after tag/main processing to create the draft GitHub Release, attach the verified artifacts with checksums and notes, and resolve the created version commit via the tag (or extend finalize to emit it), reusing the existing-tag/dangling-retry path.

## Risks / Trade-offs

**[Bot pushes directly to `main`]** -> Mitigation: bypass limited to `github-actions[bot]`; the push is fast-forward-only and carries a commit that touches `fun.ini` only and carries `[skip release]`; a rejected push is skipped, never forced

**[A merged commit fails its build or smoke test]** -> Mitigation: it gets no tag; the run continues with the next commits and finishes as failed, listing the unreleased commits. Once a later commit is released, the skipped one is never released on its own (its changes ship inside that later release): all-jobs re-runs plan from the highest tag, and finalize skips stale fresh entries already covered by a higher tag, so versions stay monotonic and `latest` always points at the newest commit

**[Failed-jobs re-run reuses a stale plan after a later release]** -> Mitigation: finalize skips any fresh entry whose released commit is already covered by an existing higher SemVer tag (newer tag exists or the commit is an ancestor of a higher tag's version commit) before artifact checks, creating no late tag/version bump; all-jobs re-runs re-plan from the highest tag and plan no covered candidate. Local simulations cover the A/B/C case where B failed and C was released

**[Release workflow fails mid-way]** -> Mitigation: finalization is idempotent - already-tagged commits are skipped, an existing tag/version commit is reused without creating another version, a dangling tag retries the fast-forward `main` update when its parent is the current `main` tip, run-scoped artifacts persist across attempts with `overwrite: true`, and GitHub Release publication recovery is completed by task group 4 (#21)

**[Re-run attempts re-upload the same artifact names]** -> Mitigation: workflow artifacts are scoped to the workflow run and persist across attempts of that run (`GITHUB_RUN_ID` is constant); `upload-artifact@v4` uses `overwrite: true` so a re-run replaces its run-scoped artifact instead of hitting a 409 conflict, finalize lists the run's artifacts from any attempt, artifacts from other runs are never visible, and dangling-tag retries (`build_count == 0`) need no artifacts

**[More than 128 planned fresh releases in one plan]** -> Mitigation: plan fails closed with a clear 256-job matrix-limit error and no emitted outputs, so a truncated matrix is never built; normal per-merge cadence keeps batches small, and retry-only entries consume no matrix slots

**[Merged PR breaks the build]** -> Mitigation: the build + smoke-test job also runs on `pull_request`, so breakage is caught before merge; if it still slips through, a fix PR produces the next release

**[Very first release run is superseded while still pending]** -> Mitigation: `cancel-in-progress: false` lets an in-progress run finish and tag; only if the first run is still pending when superseded could its commit fall outside the newer push's `event.before..HEAD` range. Its changes still ship inside the next release, and once the first tag exists every run plans from the highest SemVer `vX.Y.Z` tag so nothing is lost

**[`-Os` instead of `-O2`/`-O3` performance]** -> Accepted: binary size and the existing build configuration are preferred

**[No signing]** -> Mitigation: `.sha256` assets and an optional verification step in the README

**[`latest` redirect always points to the newest release]** -> Accepted: the pinned, tagged URL form is documented

## Migration Plan

1. Merge the version-injection PR, then the workflow PR (once the workflow exists, every `feature/*` merge releases a version)
2. Enable squash-only merges and protect `main` (PR required, bypass for `github-actions[bot]`)
3. The first release (`v0.1.0`, base `0.0.0` + minor) is created automatically by the first push to `main` with the release workflow in place; when no tag exists, only that push's commits are planned so existing history is not released
4. Follow the README instructions on a clean Windows machine and a clean Linux container to verify

## Open Questions

- None blocking. Signing, macOS/arm64 targets and `fun upgrade` are deferred follow-ups.
