## ADDED Requirements

### Requirement: System publishes to GitHub Releases
The release workflow SHALL publish each release as a GitHub Release tagged `vX.Y.Z`. When the paginated releases listing lookup contains no release with that tag yet, it SHALL create it as a draft, publish it only after all four assets (both binaries and their checksum files) are uploaded and verified, and update `main` only after publication succeeds; existing published or draft releases follow the idempotency requirement below.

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
Re-running publication for a tag SHALL leave an existing published release unchanged without requiring artifacts, SHALL publish an existing draft that already has exactly the four expected assets without requiring local artifacts, SHALL reuse an existing draft that is missing one or more expected assets (and has no unexpected assets) with staged assets instead of creating a duplicate, and SHALL create a new draft when the paginated releases listing lookup finds no release for that tag.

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
When the workflow publishes a release, it SHALL verify from a fresh paginated releases listing lookup performed after asset upload (matched by `tag_name`, with no separate release-by-tag endpoint call) that the draft's assets are exactly the two binaries and their two checksum files. A draft published without upload is verified from the initial listing lookup object. An existing already-published release is left untouched with no asset re-verification.

#### Scenario: Asset set verification after upload
- **WHEN** the workflow has uploaded assets to a draft (newly created or existing incomplete draft)
- **THEN** it performs a fresh paginated releases listing lookup after upload, matches the release by `tag_name`, verifies that the assets are exactly `fun-windows-amd64.exe`, `fun-windows-amd64.exe.sha256`, `fun-linux-amd64` and `fun-linux-amd64.sha256`, and fails publication if the set differs

#### Scenario: Existing complete draft verified without a fresh lookup
- **WHEN** the workflow is about to publish an existing complete draft without uploading any assets
- **THEN** it verifies the asset set from the initial listing-derived release object (no fresh post-upload lookup), confirms the assets are exactly `fun-windows-amd64.exe`, `fun-windows-amd64.exe.sha256`, `fun-linux-amd64` and `fun-linux-amd64.sha256`, and publishes the draft, failing publication if the set differs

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

### Requirement: Release listing lookup uses pagination
The release lookup SHALL use the authenticated paginated releases listing `gh api --paginate --slurp "repos/{owner}/{repo}/releases?per_page=100"` (outer JSON array of page arrays) matched by exact `tag_name`, because `releases/tags/{tag}` returns 404 for drafts; it SHALL NOT call the release-by-tag endpoint. A well-formed empty listing (`[]` or `[[]]`) means missing; duplicate entries with the matching `tag_name` fail closed.

#### Scenario: Release is genuinely missing
- **WHEN** the paginated releases listing is well-formed and contains no entry whose `tag_name` matches the tag
- **THEN** the workflow stages the assets and creates a draft release for the tag

#### Scenario: Well-formed empty listing
- **WHEN** the paginated releases listing is a well-formed empty listing (`[]` or `[[]]`, e.g. no releases exist yet)
- **THEN** the lookup treats the release as missing and the workflow stages the assets and creates a draft release for the tag

#### Scenario: Duplicate matching tag fails closed
- **WHEN** the paginated releases listing contains more than one entry whose `tag_name` matches the tag
- **THEN** no draft is created, no assets are uploaded or published, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero

#### Scenario: Release listing returns an existing draft
- **WHEN** the tag has a draft release that the paginated releases listing returns with a matching `tag_name`
- **THEN** the workflow classifies it as an existing draft and applies the idempotency rules above instead of creating a duplicate draft

#### Scenario: Release listing spans multiple pages
- **WHEN** the matching release for the tag appears on a later page of the paginated releases listing
- **THEN** the lookup flattens the outer array of page arrays, finds the release, and applies the same published/draft classification and asset verification

### Requirement: Release listing output is validated
Release listing raw output SHALL be non-empty valid JSON whose outer value and every page are arrays; every entry in every page SHALL be an object with non-empty string `tag_name`, boolean `draft`, and `assets` array of objects each with string `name`. Every entry on every page is shape-validated; entries for other tags are not content- or asset-set-checked. Zero-byte, unparseable, non-JSON, non-array or invalid output SHALL fail closed as a publication failure.

#### Scenario: Zero-byte listing output fails closed
- **WHEN** the releases listing command returns success with zero-byte output
- **THEN** no draft is created, no assets are uploaded or published, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero

#### Scenario: Listing entries are shape-validated
- **WHEN** any listing page is not an array, or any entry on any page (including an entry for another tag) is not an object or lacks a non-empty string `tag_name`, boolean `draft`, `assets` array or object asset `name`
- **THEN** no draft is created, no assets are uploaded or published, that entry's `main` push is skipped, a publication failure is recorded, later entries continue, and finalization exits non-zero

#### Scenario: Other-tag entries are only shape-checked
- **WHEN** an entry for another tag is a valid object with the required fields but has an unexpected asset set or draft state
- **THEN** the lookup ignores its content and the matching entry or missing-release path proceeds normally

### Requirement: Release lookup errors are publication failures
Any releases listing failure (network error, 401/403/429/5xx, zero-byte or unparseable/malformed JSON, non-array or invalid entries, or duplicate matching `tag_name`) SHALL be a publication failure for that entry: no draft, upload or publish, that entry's `main` push skipped, a publication failure recorded, later entries continue, and finalization exits non-zero. Only a well-formed listing with no matching `tag_name` (including `[]`/`[[]]`) is missing.

#### Scenario: Release lookup fails
- **WHEN** the releases listing fails with a network error, 401/403/429/5xx, malformed or unparseable JSON, non-array outer or page, non-object entry, invalid or missing `tag_name`/`draft`/`assets`/asset `name` field, or duplicate matching `tag_name`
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
