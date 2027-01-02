## Purpose

Turn every push to `main` into one versioned release tag per unreleased mainline commit, deriving SemVer bumps from merged pull request branch names and keeping `main`'s `fun.ini` version fast-forwarded to the highest SemVer `vX.Y.Z` tag.

## ADDED Requirements

### Requirement: Push to main orchestrates releases
On every push to `main` the workflow SHALL plan, build and finalize releases for unreleased commits. Pull request runs SHALL build only the pull request merge commit (`github.sha`, the `refs/pull/N/merge` event commit) and SHALL NOT create tags, version commits or push to `main`.

#### Scenario: Push to main
- **WHEN** a commit is pushed to `main`
- **THEN** the workflow plans releases for unreleased commits, builds each release on Windows and Linux, and finalizes its version commit, tag and GitHub Release

#### Scenario: Pull request run
- **WHEN** the workflow runs for a pull request targeting `main`
- **THEN** it builds only `github.sha` (the pull request merge commit) and creates no tag, version commit or push to `main`

#### Scenario: Pull request plan
- **WHEN** the plan runs for a `pull_request` event
- **THEN** it emits two platform build entries for `github.sha` with release disabled and unchanged artifact names, and emits no release entries (release count 0)

### Requirement: Unreleased commits are planned in commit order
On push to `main`, the workflow SHALL plan every releasable mainline commit (first-parent history) since the highest SemVer `vX.Y.Z` tag (including dangling tags; malformed `v*` tags ignored), oldest to newest, as one release each. Merged PR branch commits that are not first-parent commits SHALL NOT be released individually. If no `vX.Y.Z` tag exists, candidates SHALL be limited to mainline commits introduced by the triggering push.

#### Scenario: Several unreleased commits
- **WHEN** a run starts and more than one releasable mainline commit exists since the highest SemVer `vX.Y.Z` tag (for example after several merges close together, or after a superseded pending run)
- **THEN** one release is planned per mainline commit, processed oldest to newest, each with its own version and tag

#### Scenario: Merged PR branch with several commits
- **WHEN** a pull request branch with multiple commits is merged into `main`
- **THEN** only the mainline merge or squash commit (first-parent history) is planned as one release and the branch commits are not released individually

#### Scenario: First release without a tag
- **WHEN** no `vX.Y.Z` tag exists and a push introduces commits to `main`
- **THEN** only mainline (first-parent) commits introduced by that push are planned and existing repository history is not released

#### Scenario: Tag selection
- **WHEN** multiple `v*` tags exist, including a dangling tag and a malformed version tag
- **THEN** both the candidate boundary and the version base use the highest SemVer `vX.Y.Z` tag (dangling included, malformed ignored)

### Requirement: Release plan fails closed above the matrix job limit
The workflow SHALL fail the plan closed (non-zero, emitting no plan outputs) when planned fresh releases multiplied by the two platform build legs would exceed GitHub Actions' 256-job matrix limit. Covered, skipped and retry-only entries SHALL NOT count toward the matrix cap.

#### Scenario: Plan exceeds the matrix limit
- **WHEN** the plan would create more than 256 build matrix jobs (for example 129 fresh releases, 258 jobs)
- **THEN** the plan fails with a matrix-limit error and emits no outputs, so no build or finalize job runs

#### Scenario: Plan at the matrix limit
- **WHEN** the plan would create exactly 256 build matrix jobs (128 fresh releases on two platforms)
- **THEN** the plan succeeds and emits the matrix and release outputs

#### Scenario: Retry entries do not count toward the cap
- **WHEN** the plan includes dangling-tag retry entries alongside fresh releases
- **THEN** only fresh releases contribute build matrix jobs to the 256-job cap and retry entries emit no matrix entries

### Requirement: Workflow runs are serialized
The workflow SHALL serialize runs in a concurrency group keyed to the triggering ref with cancellation of in-progress runs disabled, so a running release is never canceled mid-way and a pending run may be superseded safely.

#### Scenario: New push while a release is running
- **WHEN** a push to `main` arrives while a release run is in progress
- **THEN** the in-progress run continues to completion and the newer run waits for it

#### Scenario: Pending run superseded
- **WHEN** a pending run is superseded by a newer push before it starts and a highest SemVer `vX.Y.Z` tag exists
- **THEN** the next run plans all commits since that tag so no unreleased commit is lost

### Requirement: Version bump follows the PR branch name
The workflow SHALL determine each commit's bump level from the head branch of the merged pull request that produced it: `major/*` bumps major, `feature/*` bumps minor, and any other branch or no associated pull request bumps patch.

#### Scenario: Feature branch
- **WHEN** the pull request head branch starts with `feature/`
- **THEN** the minor version is bumped

#### Scenario: Major branch
- **WHEN** the pull request head branch starts with `major/`
- **THEN** the major version is bumped

#### Scenario: Any other branch or no pull request
- **WHEN** the pull request head branch has any other prefix (`fix/`, `chore/`, `doc/`, or an unrecognized name) or the commit has no associated pull request
- **THEN** the patch version is bumped

#### Scenario: First release base version
- **WHEN** no release tag exists yet
- **THEN** the base version is `0.0.0` and the bump rule is applied (a `feature/*` PR yields `v0.1.0`)

### Requirement: Version numbers are assigned sequentially
Version numbers SHALL be assigned in one sequence across all planned commits oldest to newest, including commits whose build later fails, so later versions stay monotonic and a re-run computes the same plan.

#### Scenario: Mixed bumps in one run
- **WHEN** commits from a `feature/*` branch, a `fix/*` branch and a `major/*` branch are planned from `0.0.0`
- **THEN** they receive `v0.1.0`, `v0.1.1` and `v1.0.0` in commit order

#### Scenario: Failed commit keeps its place in the sequence
- **WHEN** commits A, B and C are planned and B fails its build while C succeeds
- **THEN** C keeps the version planned after B's increment rather than reusing B's version

#### Scenario: Re-run yields the same plan
- **WHEN** the workflow is re-run after a failure before any later release has been tagged
- **THEN** the remaining commits are planned with the same versions as before

### Requirement: Commits with skip marker or existing tag are skipped
The workflow SHALL skip commits whose subject line (first line, which for a squash merge is the PR title) contains the literal substring `[skip release]`, commits with any commit-message line whose whitespace-trimmed content equals `[skip release]` exactly, and commits covered by an existing `vX.Y.Z` tag, releasing none of them and not advancing the version sequence. A body-only prose mention (for example in backticks when documenting how to skip) SHALL NOT skip a commit.

#### Scenario: Commit with skip marker in subject
- **WHEN** a commit whose subject line contains the literal substring `[skip release]` lands on `main`
- **THEN** no release or tag is created for it and later releases are not affected by it

#### Scenario: Commit with standalone skip marker line
- **WHEN** a commit has a commit-message line whose content trimmed of leading and trailing whitespace equals `[skip release]` exactly and a subject line that does not contain the marker
- **THEN** no release or tag is created for it, it consumes no version, and later releases are not affected by it

#### Scenario: Marker mentioned in commit body prose
- **WHEN** a commit body mentions `[skip release]` in prose (for example enclosed in backticks while documenting how to skip a release) but its subject line does not contain `[skip release]` and no line's trimmed content equals `[skip release]` exactly
- **THEN** the commit is not skipped and a release is planned for it with the next version in sequence

#### Scenario: Already-tagged commit
- **WHEN** a commit is the target of an existing `vX.Y.Z` tag or the parent of a version commit targeted by one
- **THEN** it is not planned again and no duplicate version commit or tag is created

#### Scenario: Version commit is not released
- **WHEN** a later run lists commits since the highest SemVer `vX.Y.Z` tag
- **THEN** version commits (`Release vX.Y.Z [skip release]`, whose subject line contains the marker) are never released themselves

### Requirement: Each release is a version commit
The workflow SHALL create for each release a version commit on top of the released commit that changes only `fun.ini` to `version = X.Y.Z`, with message `Release vX.Y.Z [skip release]`. The tag `vX.Y.Z` SHALL point at that commit and the released binaries SHALL be built from its tree.

#### Scenario: Tagged tree carries the version
- **WHEN** release `vX.Y.Z` has been created
- **THEN** the commit tagged `vX.Y.Z` has the released commit as its parent, changes only `fun.ini` to `version = X.Y.Z`, and carries the message `Release vX.Y.Z [skip release]`

#### Scenario: Binaries are built from the tagged tree
- **WHEN** the Windows and Linux binaries for release `vX.Y.Z` are built
- **THEN** each is built from the same tree as the tagged version commit and reports version `vX.Y.Z`

### Requirement: Release artifacts are keyed by release version
The workflow SHALL upload pull request build artifacts under the unchanged asset names and release build artifacts under names containing the release version (`vX.Y.Z-fun-windows-amd64.exe` and `vX.Y.Z-fun-linux-amd64`), so releases built in one run do not collide.

#### Scenario: Pull request artifact names
- **WHEN** a pull request run uploads a built binary
- **THEN** the artifact name is `fun-windows-amd64.exe` on Windows or `fun-linux-amd64` on Linux

#### Scenario: Several releases in one run
- **WHEN** one run builds releases `v0.1.0` and `v0.2.0`
- **THEN** each release's Windows and Linux artifacts are uploaded under names keyed by that release's version

### Requirement: main is updated fast-forward-only
The workflow SHALL publish a release's GitHub Release before pushing its version commit to `main`. It SHALL push the version commit to `main` only when the released commit is the current remote `main` tip, using a fast-forward push. A push skipped because `main` moved or rejected by a non-fast-forward race SHALL NOT fail the run; a publication failure SHALL skip that entry's `main` push and fail the run non-zero. The workflow SHALL never force-push or rebase.

#### Scenario: Released commit is the tip
- **WHEN** release `vX.Y.Z` for the current tip commit of `main` has been tagged and its GitHub Release published
- **THEN** `main` advances by one commit (`Release vX.Y.Z [skip release]`) whose only change is the `fun.ini` version

#### Scenario: Publication precedes main update
- **WHEN** GitHub Release publication has not succeeded for a release whose released commit is the remote `main` tip
- **THEN** its version commit is not pushed to `main`, the tag remains pushed, and the run reports a publication failure with non-zero exit

#### Scenario: Multiple releases in one run
- **WHEN** commits A, B and C are released in one run while the remote `main` tip is C
- **THEN** only C's version commit is pushed to `main`, and A's and B's version commits remain reachable through their tags

#### Scenario: main moved during the build
- **WHEN** another commit was merged to `main` while a release was being built
- **THEN** no push to `main` happens for that release, the run continues, and the version commit remains reachable through its tag

#### Scenario: Rejected push
- **WHEN** the fast-forward push of the version commit is rejected
- **THEN** the push is skipped, the run continues, and the next run retries for the newest release

#### Scenario: Next run catches up
- **WHEN** a later run releases the newest commit on `main`
- **THEN** `main` is advanced to that release's version commit and `fun.ini` on `main` equals the highest SemVer tag

#### Scenario: Failed release leaves main untouched
- **WHEN** a commit's build or smoke test fails
- **THEN** no version commit for it is pushed to `main` and `fun.ini` on `main` still shows the previous version

#### Scenario: No history rewriting
- **WHEN** the workflow updates `main` or pushes tags
- **THEN** it never force-pushes or rebases

### Requirement: Failed commits are not tagged
A commit whose build or smoke test fails on either platform SHALL NOT be tagged or have a version commit pushed to `main`. The run SHALL continue with later planned commits and finish failed if any commit whose fresh entry was not skipped as covered by a later release remains unreleased, listing those commits.

#### Scenario: Broken commit in the middle
- **WHEN** commits A, B and C are planned and B fails its smoke test
- **THEN** A and C are tagged and released, B is not, and the run is reported as failed naming B

#### Scenario: Missing platform artifact
- **WHEN** either platform artifact is missing for a planned fresh release
- **THEN** no version commit or tag is created or moved for that commit, existing tags are left untouched, and later planned releases continue

#### Scenario: Skipped commit is never released late
- **WHEN** a later commit has already been tagged
- **THEN** an earlier skipped commit is not released on its own, so release versions stay in commit order and the newest tag covers the newest commit

#### Scenario: Retry before anything newer is released
- **WHEN** the workflow is re-run after a failure caused by the build environment and no later commit has been tagged
- **THEN** the commit is attempted again with the same planned version

### Requirement: Failed runs can be re-run safely
Release finalization SHALL be idempotent across re-runs: an existing `vX.Y.Z` tag and version commit SHALL be reused without creating another version, GitHub Release publication SHALL complete or no-op before `main` is updated, and a dangling tag SHALL retry publication and then the fast-forward `main` update when its parent is the current remote `main` tip. Workflow artifacts are run-scoped and artifacts from a different run are never used for fresh-entry build checks.

#### Scenario: Re-run after main update did not happen
- **WHEN** the workflow is re-run (including re-running finalization alone) after a tag was created but its version commit was not pushed to `main`
- **THEN** the existing tag and version commit are reused without checking workflow-run build artifacts, no duplicate version is created, publication completes or no-ops (published no-op, complete draft without artifacts, or repository artifact fallback), and the fast-forward `main` update is retried after publication succeeds when its parent is the current remote `main` tip

#### Scenario: Dangling tag after main moved
- **WHEN** a tag exists whose version commit is not on `main` and its parent is no longer the remote `main` tip when the plan runs
- **THEN** the plan emits no retry entry for it, no build or retry push is attempted, and the existing tag and version commit are preserved; if that tag has no published GitHub Release it stays unpublished until published manually (known cross-run limitation; plan changes are out of scope)

#### Scenario: Re-run all jobs after pre-tag failure
- **WHEN** the workflow failed before any version commit or tag was created and is re-run with all jobs
- **THEN** build entries re-upload the same artifact names using `overwrite: true` and finalization reads artifacts of the same workflow run (across attempts) to create the version commit and tag

#### Scenario: Re-run failed jobs after a build-leg failure
- **WHEN** one platform build leg failed for a commit that has not been superseded by a later tagged release and only failed jobs are re-run after the failure is resolved
- **THEN** the successful platform's artifact from the earlier attempt remains visible because artifacts are run-scoped, the re-run leg uploads its artifact, and finalization completes the release once both artifacts of the workflow run exist

#### Scenario: Artifacts from another workflow run
- **WHEN** finalization checks build artifacts for a fresh planned entry
- **THEN** only artifacts belonging to its workflow run (`GITHUB_RUN_ID`) are used and artifacts from a different run are ignored, except that the publication fallback for a missing release or a draft missing expected assets with no unexpected/extra assets may use the non-expired repository-level artifact with the version-qualified artifact name and highest numeric artifact `id` produced by a trusted release-workflow `push` run on `main` in this repository (verified via the runs API)

#### Scenario: Missing run artifacts
- **WHEN** finalization runs and the required artifacts for a fresh planned commit are absent from the workflow run
- **THEN** existing tags are left untouched, no version commit or tag is created or moved for the affected commit, and the run exits non-zero listing the unreleased commits

#### Scenario: Re-run after completion
- **WHEN** the workflow is re-run after a release was tagged and `main` was updated
- **THEN** no new version commit or tag is created and the plan contains no releases for it

### Requirement: Existing release tags are never overwritten
The workflow SHALL reuse an existing `vX.Y.Z` tag only when it points at a version commit whose parent is the released commit; a mismatched existing tag SHALL NOT be moved, deleted or replaced, and finalization SHALL fail without creating a duplicate version. Existing-tag reuse SHALL be checked before artifact verification, so a matching existing tag is reused without requiring workflow artifacts.

#### Scenario: Mismatched existing tag
- **WHEN** an existing tag `vX.Y.Z` points at a commit that is not the expected version commit on the released commit
- **THEN** the tag is not moved, deleted or replaced, no duplicate version commit or tag is created, and finalization fails naming the affected commit

#### Scenario: Matching existing tag bypasses artifact check
- **WHEN** finalization processes a fresh plan entry whose matching `vX.Y.Z` tag already points at the expected version commit and the workflow run's artifacts are absent
- **THEN** the tag and version commit are reused without workflow-run build-artifact verification, publication completes or no-ops (published no-op, complete draft without artifacts, or repository artifact fallback), and the fast-forward `main` update is retried only after publication succeeds

### Requirement: Stale plan entries are skipped when a later release covers the commit
The workflow SHALL skip any fresh plan entry whose released commit is already covered by an existing higher SemVer `vX.Y.Z` release (a higher version tag exists or the released commit is an ancestor of a higher tag's version commit), creating no late tag, version bump or version commit for it; covered entries SHALL NOT be counted in the unreleased list or reported as build failures.

#### Scenario: Failed-jobs re-run keeps a failed earlier commit unreleased
- **WHEN** commits A, B and C were planned, B failed its build, A and C were tagged, and failed jobs are re-run with the original plan output
- **THEN** B's fresh entry is skipped as already covered by C's higher release tag, B stays untagged with no late version bump or tag, no late release is created, and B is not counted in the unreleased list or reported as a failure

#### Scenario: All-jobs re-run plans from the newest tag
- **WHEN** commits A, B and C were planned, B failed, A and C were tagged, and the workflow is re-run with all jobs
- **THEN** the plan re-runs from the highest SemVer tag (C's version commit) and plans no candidate for B, so B is never attempted or tagged

### Requirement: Retry-only plans finalize without builds
When a plan has only dangling-tag retry entries (`count > 0`, `build_count == 0`), the workflow SHALL skip the build matrix and still finalize: publication no-ops for a published release or publishes a complete draft without artifacts, falls back to repository-level artifacts for a missing release or draft missing expected assets with no extras, and pushes the existing version commit fast-forward-only to `main` only after publication succeeds when its parent is the current remote `main` tip.

#### Scenario: Retry-only plan with published release
- **WHEN** the plan emits only retry entries (`count > 0`, `build_count == 0`), the tag's GitHub Release is already published, and the tag's version commit parent is the current remote `main` tip
- **THEN** no build matrix entries run, finalization runs on push, publication is a no-op without requiring artifacts, and the existing version commit is pushed fast-forward-only to `main`

#### Scenario: Retry-only plan with complete draft
- **WHEN** the plan emits only retry entries and the tag's GitHub Release is a draft with exactly the four expected assets attached while local build artifacts are absent
- **THEN** no build matrix entries run, finalization publishes the draft without re-uploading assets, and then pushes the existing version commit fast-forward-only to `main` when its parent is the tip

#### Scenario: Retry-only plan with missing release or draft missing expected assets
- **WHEN** the plan emits only retry entries and the tag's GitHub Release is missing or a draft whose asset names are a strict subset of the expected four (one or more expected assets missing, no unexpected/extra assets) while local build artifacts are absent
- **THEN** finalization fetches both binaries via repository-level artifact lookup and `gh run download`, publishes the release, and pushes the existing version commit fast-forward-only to `main`; if lookup, download or publication fails, `main` is not pushed, the tag remains dangling, and the run fails non-zero reporting a publication failure

#### Scenario: Retry-only plan with draft containing an unexpected extra asset
- **WHEN** the plan emits only retry entries and the tag's GitHub Release is a draft containing any unexpected or extra asset not among the four expected names while local build artifacts are absent
- **THEN** exact-four-asset verification fails, nothing is published, the extra asset is not removed, `main` is not pushed, the tag remains dangling, a publication failure is recorded, and the run exits non-zero

#### Scenario: Retry-only plan main moves before finalize
- **WHEN** the plan emits retry entries while the tag's version commit parent equals the remote `main` tip, and remote `main` moves before finalization retries
- **THEN** no build matrix entries run, finalization rechecks the remote `main` tip before publication and skips the retry without creating or publishing a release, the retry's `main` push is skipped, the existing tag and version commit are preserved, and finalization exits 0

#### Scenario: Retry-only plan main moves during publication
- **WHEN** the retry's version commit parent is still the remote `main` tip when finalization starts publication, and remote `main` moves before the fast-forward `main` push
- **THEN** the release for the tag may already be published, only the `main` push is skipped, the existing tag and version commit are preserved, and the run does not fail

### Requirement: Workflow permissions are least privilege
The workflow SHALL declare top-level `contents: read`; `plan` SHALL grant only `contents: read` and `pull-requests: read`; `build` SHALL inherit read-only permissions with no write scope; `finalize` SHALL grant `contents: write` and `actions: read`, and no other job SHALL grant write access.

#### Scenario: Plan permissions
- **WHEN** the planning job runs
- **THEN** its token has `contents: read` and `pull-requests: read` and no write scope

#### Scenario: Build permissions
- **WHEN** the build job runs
- **THEN** it inherits top-level read-only permissions and grants no write scope

#### Scenario: Finalize permissions
- **WHEN** the finalizing job creates tags or updates `main`
- **THEN** its token has `contents: write` and `actions: read`, and it is the only job with `contents: write`

### Requirement: main accepts changes only through pull requests
Repository merge settings SHALL allow squash merges only. `main` SHALL have an active ruleset on `refs/heads/main` blocking deletion and non-fast-forward updates, requiring squash-only pull request merges, and requiring checks `plan`, `Build (windows-latest)` and `Build (ubuntu-latest)` from integration 15368. The sole bypass actor SHALL be a `DeployKey` (`bypass_mode: always`), used by release finalize (`ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}`).

#### Scenario: Maintainer direct push rejected
- **WHEN** a repository admin or maintainer pushes a new commit directly to `main` (non-force)
- **THEN** GitHub rejects the push and `main` is unchanged

#### Scenario: Force-push or deletion blocked
- **WHEN** a repository admin attempts to force-push or delete `main`
- **THEN** GitHub rejects the update and `main` is unchanged

#### Scenario: Pull request merge adds one squash commit
- **WHEN** a pull request containing several commits is squash-merged into `main`
- **THEN** `git rev-list --count <before>..<after>` is 1 and the new `main` commit has a single parent

#### Scenario: Required checks block merge until green
- **WHEN** a pull request targets `main` and any required check (`plan`, `Build (windows-latest)`, `Build (ubuntu-latest)`) has not passed
- **THEN** the pull request cannot be merged

#### Scenario: Required check provenance is GitHub Actions
- **WHEN** a check run named `plan`, `Build (windows-latest)` or `Build (ubuntu-latest)` passes from an integration other than 15368
- **THEN** it does not satisfy the required status check and the pull request cannot be merged

#### Scenario: Ruleset bypass is DeployKey only
- **WHEN** the active ruleset on `refs/heads/main` is read through the ruleset API
- **THEN** `bypass_actors` contains only a `DeployKey` actor with `bypass_mode: always` and no admin, team, user or Integration bypass

#### Scenario: Release deploy key bypasses the ruleset
- **WHEN** the release workflow's `finalize` job checks out with `with.ssh-key` set to the exact value `${{ secrets.RELEASE_DEPLOY_KEY }}` and pushes the fast-forward `Release vX.Y.Z [skip release]` version commit to `main`
- **THEN** the push succeeds because the repository-scoped deploy key is the only bypass actor on the ruleset

#### Scenario: Non-squash merge methods disabled in settings
- **WHEN** repository merge settings are read
- **THEN** squash merging is enabled and merge commits and rebase merges are disabled

#### Scenario: Non-squash merge attempts rejected
- **WHEN** a merge-commit or rebase-merge is attempted on a pull request
- **THEN** the method is unavailable and the pull request cannot be merged that way

### Requirement: Finalize authenticates git writes with the deploy key
The `finalize` job's `actions/checkout@v4` step SHALL set its `ssh-key` input to the exact value `${{ secrets.RELEASE_DEPLOY_KEY }}` (other checkout inputs are unchanged) so its git fetches, tag pushes and fast-forward `main` pushes authenticate over SSH with the repository-scoped write deploy key; no other job SHALL receive that secret.

#### Scenario: Finalize checkout uses the deploy key
- **WHEN** the `finalize` job checks out the repository
- **THEN** its checkout step sets the `ssh-key` input to the exact value `${{ secrets.RELEASE_DEPLOY_KEY }}` (alongside its other inputs such as fetch-depth/ref) and its `git push` / `git ls-remote` use the SSH remote

#### Scenario: Deploy key secret is confined to finalize
- **WHEN** `plan` or `build` runs or a workflow runs for a pull request from a fork
- **THEN** the checkout does not configure `ssh-key` and `RELEASE_DEPLOY_KEY` is not available to that job

#### Scenario: Workflow validator rejects missing or wrong deploy key
- **WHEN** the workflow validation script runs against a copy where the `finalize` checkout omits `ssh-key` or uses a different value
- **THEN** validation fails

### Requirement: Branch-naming rules are documented for contributors
`.github/pull_request_template.md` and `docs/release.md` SHALL document the version-bump branch-naming rule: `major/*` branches bump major, `feature/*` branches bump minor, and any other branch name bumps patch; the PR template SHALL state the release impact of each branch prefix.

#### Scenario: PR template documents branch naming
- **WHEN** a contributor opens a pull request
- **THEN** the template states the branch-naming rule (`major/*` major, `feature/*` minor, anything else patch) and its release impact

#### Scenario: Runbook documents branch naming
- **WHEN** `docs/release.md` is read
- **THEN** its opening branch-naming section states the same `major/*` / `feature/*` / other version-bump rule
