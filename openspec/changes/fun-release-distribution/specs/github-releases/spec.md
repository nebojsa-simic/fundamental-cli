## ADDED Requirements

### Requirement: System publishes to GitHub Releases
The release workflow SHALL publish each release as a GitHub Release tagged `vX.Y.Z`. When the release does not exist yet, it SHALL create it as a draft, publish it only after all four assets (both binaries and their checksum files) are uploaded and verified, and update `main` only after publication succeeds; existing published or draft releases follow the idempotency requirement below.

#### Scenario: Release is created from a tag
- **WHEN** the workflow publishes a release
- **THEN** a GitHub Release exists for tag `vX.Y.Z` with that version's binaries and checksum files attached

#### Scenario: Release is published only when complete
- **WHEN** asset upload or attachment verification fails
- **THEN** the release remains a draft and is not published

#### Scenario: Version in binary matches the tag
- **WHEN** the `fun-windows-amd64.exe` or `fun-linux-amd64` asset from release `vX.Y.Z` is run with `version`
- **THEN** it prints `fun vX.Y.Z`

### Requirement: Release publication is idempotent
Re-running publication for a tag SHALL leave an existing published release unchanged without requiring artifacts, SHALL publish an existing draft that already has exactly the four expected assets without requiring local artifacts, SHALL reuse an existing draft that is missing one or more expected assets (and has no unexpected assets) with staged assets instead of creating a duplicate, and SHALL create a new draft when the release lookup returns 404.

#### Scenario: Existing published release
- **WHEN** the workflow re-runs for a tag whose GitHub Release is already published
- **THEN** publication is a no-op success, the release and its assets are left unchanged, and no artifacts or asset re-verification are required

#### Scenario: Existing complete draft
- **WHEN** the tag already has a draft release with exactly the four expected asset names and local artifacts are absent
- **THEN** the workflow publishes that draft without re-uploading assets or creating another release

#### Scenario: Existing draft with missing expected assets
- **WHEN** the tag has a draft release whose asset names are a strict subset of the four expected names (one or more expected assets missing, no unexpected assets)
- **THEN** the workflow reuses that draft, stages assets, uploads them with `--clobber`, verifies the asset names, and publishes the same draft without creating another

#### Scenario: Existing draft with an unexpected extra asset
- **WHEN** the tag has a draft release whose asset names include an unexpected asset not among the four expected names
- **THEN** verification of the exact four asset names fails, the draft is not published, its extra asset is not removed, that entry's `main` push is skipped, a publication failure is recorded, and finalization exits non-zero

### Requirement: Published release has the exact expected asset set
When the workflow publishes a release, it SHALL verify through the release API that the draft's assets are exactly the two binaries and their two checksum files. An existing already-published release is left untouched with no asset re-verification.

#### Scenario: Asset set verification
- **WHEN** the workflow is about to publish a release draft
- **THEN** it verifies through the release API that the assets are exactly `fun-windows-amd64.exe`, `fun-windows-amd64.exe.sha256`, `fun-linux-amd64` and `fun-linux-amd64.sha256` and fails publication if the set differs

### Requirement: Checksum files use sha256sum format
Each `<binary-name>.sha256` asset SHALL contain a single `<sha256>  <binary-name>` line (lowercase hexadecimal digest, two spaces, trailing newline) compatible with `sha256sum -c`.

#### Scenario: Checksum file content
- **WHEN** a checksum file is attached to a release
- **THEN** its content is `<hex>  <asset>\n` for the matching binary and `sha256sum -c` accepts it

### Requirement: Publication failures are reported separately and skip main update
When publication fails for a release entry, finalization SHALL record `<tag> <commit> (release publication failed: <reason>)` in a publication-failure summary separate from the unreleased-commit list, skip that entry's `main` push, continue with later entries, and exit non-zero without creating a duplicate version commit or tag. The pushed tag remains and `main` is unchanged; a new push past it leaves the release unpublished (known cross-run limitation, plan changes out of scope).

#### Scenario: Publication failure
- **WHEN** publishing the release for a tagged entry fails
- **THEN** the failure is recorded as a release publication failure (not as an unreleased commit), that entry's `main` push is skipped, later entries continue, and finalization exits non-zero without a duplicate version commit or tag

#### Scenario: Missing artifacts for a missing release or draft missing expected assets
- **WHEN** the tag's release is missing or a draft whose asset names are a strict subset of the expected four (one or more expected assets missing, no unexpected/extra assets) and the required artifacts are absent locally and repository-level artifact lookup or download fails
- **THEN** publication fails, the failure is reported, that entry's `main` push is skipped, and finalization exits non-zero

#### Scenario: Failed publication is recovered by re-running the workflow
- **WHEN** publication failed after the tag was pushed and `main` is unchanged with the released commit still its remote tip
- **THEN** the pushed tag remains, `main` stays unchanged, and re-running the failed workflow reuses the existing tag and version commit to complete publication (using run artifacts or repository-level artifact fallback if needed) and pushes `main` only after publication succeeds

#### Scenario: Failed publication is recovered by a dangling-tag retry plan
- **WHEN** publication failed after the tag was pushed and a plan run still emits a dangling-tag retry entry before `main` moves
- **THEN** that retry entry completes publication using repository-level artifact fallback if needed and pushes `main` only after publication succeeds

#### Scenario: New push leaves an earlier unpublished tag orphaned
- **WHEN** a new push moves `main` past the released commit whose tag exists without a published GitHub Release
- **THEN** the plan emits no retry entry for the old tag, the tag and version commit remain, and the old release stays unpublished until published manually (known cross-run limitation; plan changes are out of scope)

### Requirement: Release lookup errors are publication failures
The release-by-tag lookup SHALL treat only an HTTP 404 with JSON message `Not Found` as a missing release. Any other failure (network error, 401/403/5xx, malformed or unparseable response, or unexpected JSON) SHALL be a publication failure for that entry without creating a draft, uploading assets or publishing, skipping its `main` push.

#### Scenario: Release is genuinely missing
- **WHEN** the release-by-tag lookup returns HTTP 404 with JSON `{"message":"Not Found"}`
- **THEN** the workflow stages the assets and creates a draft release for the tag

#### Scenario: Release lookup fails other than 404
- **WHEN** the release-by-tag lookup fails with a network error, 401/403/5xx, malformed response or unexpected JSON
- **THEN** no draft is created, no assets are uploaded or published, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero

### Requirement: Repository artifact fallback uses trusted runs only
Repository-level artifact fallback SHALL use only non-expired artifacts whose `workflow_run.head_branch == "main"` with numeric `workflow_run.id`, matching `repository_id == head_repository_id`, and runs API confirmation of `event == "push"`, `head_branch == "main"`, `path == ".github/workflows/release.yml"` and same repository ids. Failing candidates are skipped to the next lower numeric artifact `id`; a run-details API failure or no trusted artifact fails publication.

#### Scenario: Untrusted PR, fork or other-workflow artifacts are ignored
- **WHEN** repository artifacts include matching-name non-expired artifacts from a PR run, a fork run or another workflow with higher artifact ids than a trusted release-workflow `push` run on `main` in this repository
- **THEN** the untrusted candidates fail provenance and are skipped, and the trusted run's artifact is downloaded and published

#### Scenario: Run-details API failure fails closed
- **WHEN** the runs API verification for a candidate fails with a network error, 401/403/5xx or malformed response
- **THEN** publication fails without downloading or publishing any untrusted artifact, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero

#### Scenario: No trusted repository artifact exists
- **WHEN** no repository artifact candidate passes provenance verification
- **THEN** publication fails, nothing is downloaded or published, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero
