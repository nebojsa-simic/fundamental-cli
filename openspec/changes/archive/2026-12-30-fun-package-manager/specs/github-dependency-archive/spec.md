# github-dependency-archive Specification

## Purpose

Defines the GitHub release-archive transport for `github://` dependencies: reference resolution, bounded in-process HTTPS download, optional SHA-256 verification, filtered staged extraction with rollback, and archive-digest reporting.

## ADDED Requirements

### Requirement: GitHub release-archive transport and resolution
The installer SHALL accept only `github://<owner>/<repo>` release-archive specifications and reject other transports. Absent reference or `latest` SHALL resolve the newest release tag from release metadata; a 40-hex reference SHALL be a commit fetched directly without release lookup with a lowercase request path; any other reference SHALL be a tag. Resolution, download, and extraction SHALL occur in-process with the vendored HTTPS stack and no git executable or child process.

#### Scenario: Absent or latest reference resolves newest release
- **WHEN** `github://owner/repo` or `github://owner/repo@latest` is installed
- **THEN** the installer requests release metadata and uses the returned tag as the resolved tag

#### Scenario: Commit reference fetched directly
- **WHEN** a specification with a 40-hex reference in either case is installed
- **THEN** no release lookup runs, the commit archive path uses the lowercase hash, and the resolved tag is empty

#### Scenario: Tag reference fetched as tag
- **WHEN** `github://owner/repo@v1.2.3` is installed
- **THEN** no release lookup runs and the archive is fetched for tag `v1.2.3`

#### Scenario: Non-GitHub transport rejected
- **WHEN** a `file://`, `https://`, `ssh://`, `git://`, or `git+file://` specification is passed to the GitHub installer
- **THEN** it fails with the unsupported-transport error and makes no filesystem changes

### Requirement: Bounded HTTP retries and fetch caps
Requests SHALL make at most 6 attempts and fail without retry on non-200 responses. Metadata responses SHALL be capped at 256 KiB and downloaded compressed archives at 64 MiB; exceeding a cap fails with the release-metadata or archive-too-large error before digest verification, decompression, staging, or extraction, leaving `vendor/` untouched.

#### Scenario: Transient failure retried and bound exhausted
- **WHEN** early transport attempts fail and a later attempt returns HTTP 200, or every attempt fails
- **THEN** the request succeeds after the retry or stops after exactly six attempts with a network error

#### Scenario: Metadata response cap rejected
- **WHEN** the release metadata response exceeds 256 KiB
- **THEN** the install fails with the release-metadata error without an archive request or changes to `vendor/`

#### Scenario: Compressed archive cap rejected before digest
- **WHEN** the compressed archive response exceeds 64 MiB, even when the supplied digest is also wrong
- **THEN** the install fails with the archive-too-large error before digest verification, staging, or extraction and leaves `vendor/` untouched

### Requirement: Digest verification and decompression cap
A supplied `#sha256=` digest SHALL be verified against the downloaded compressed archive before bounded decompression; mismatch fails before decompression and leaves `vendor/` untouched, and an absent digest skips verification. Decompressed output SHALL be capped at 256 MiB and fail with archive-too-large after digest verification and before staging or extraction.

#### Scenario: Digest mismatch wins over over-cap decompressed output
- **WHEN** the specification digest mismatches the downloaded archive and its decompressed output would also exceed 256 MiB
- **THEN** the install fails with the digest-mismatch error without decompressing, staging, or extracting and preserves any existing destination

#### Scenario: Digest mismatch rejected
- **WHEN** the specification digest differs from the SHA-256 of the downloaded compressed archive within the compressed cap
- **THEN** the install fails with the digest-mismatch error before decompression or staging and preserves any existing destination

#### Scenario: Decompressed output cap rejected after digest
- **WHEN** the compressed archive is within 64 MiB but decompressed output exceeds 256 MiB, including forged small ISIZE with actual output over cap
- **THEN** the install fails with the archive-too-large error after digest verification (or with no digest) and before staging or extraction, leaving `vendor/` untouched

### Requirement: Archive digest and resolved tag reporting
On success the installer SHALL report the resolved release tag (empty for commit references) and the SHA-256 digest of the downloaded compressed archive as 64 lowercase hex, whether or not the specification supplied a digest. On failure both fields SHALL be cleared.

#### Scenario: Successful install reports tag and computed digest
- **WHEN** `github://owner/repo@v1.2.3` installs successfully and the archive hashes to lowercase digest `9f2c...`
- **THEN** the result reports resolved tag `v1.2.3` and archive digest `9f2c...` even without a supplied digest

#### Scenario: Commit install reports digest and empty tag
- **WHEN** a 40-hex commit reference installs successfully
- **THEN** the result reports an empty resolved tag and the lowercase 64-hex archive digest

#### Scenario: Failure clears digest and tag
- **WHEN** installation fails at resolution, metadata, download, cap, digest, decompression, extraction, or swap
- **THEN** the result reports an empty resolved tag and an empty archive digest

### Requirement: Staged filtered extraction and rollback
Only entries under `arch/`, `include/`, and `src/` after stripping the top-level archive folder SHALL be extracted; symlinks and special entries are skipped, unsafe selected paths fail, and other entries are ignored. Installation SHALL stage inside `vendor/`, replace `vendor/<name>` only after complete success, preserve any existing destination on failure with rollback and cleanup, and never touch `fun.ini`.

#### Scenario: Only selected directories extracted
- **WHEN** an archive contains `arch/`, `include/`, `src/`, `docs/`, and `README.md` under a top-level folder
- **THEN** `vendor/<name>` contains only `arch/`, `include/`, and `src/` with the top-level folder stripped

#### Scenario: Symlinks and special entries skipped
- **WHEN** an archive contains a symlink or special entry under a selected directory
- **THEN** extraction skips that entry and creates no link or special entry

#### Scenario: Failure preserves existing destination
- **WHEN** download, verification, decompression, extraction, or swap fails while `vendor/<name>` exists
- **THEN** the old `vendor/<name>` tree is intact and no staging or partial install remains

#### Scenario: Manifest untouched
- **WHEN** a GitHub install succeeds or fails while a `fun.ini` exists
- **THEN** the manifest contents are byte-for-byte unchanged and no manifest is created when absent
