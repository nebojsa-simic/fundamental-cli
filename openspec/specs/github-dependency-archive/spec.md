# github-dependency-archive Specification

## Purpose

Defines the GitHub release-archive transport for `github://` dependencies: reference and commit resolution, bounded HTTPS download and size limits, bounded decompression, optional SHA-256 verification, filtered staged extraction into `vendor/<name>` with rollback-safe replacement, resolved-tag reporting, and dependency-named diagnostics.

## Requirements

### Requirement: GitHub specification handling
The installer SHALL accept a parsed `FunDepSpec` using GitHub release transport and a NUL-terminated dependency name. It SHALL reject non-GitHub transports as unsupported-transport, malformed or inconsistent specification fields as invalid-specification, invalid dependency names as invalid-name, and direct NULL arguments as null-argument.

#### Scenario: Valid GitHub specification accepted
- **WHEN** the parsed specification `github://nebojsa-simic/fundamental@v0.2.0` and name `fundamental` are passed to the installer
- **THEN** the GitHub release-archive installer proceeds using owner `nebojsa-simic`, repo `fundamental`, and tag reference `v0.2.0`

#### Scenario: Non-GitHub transport rejected
- **WHEN** a `file://`, `https://`, `ssh://`, `git://`, or `git+file://` specification is passed to the GitHub installer
- **THEN** it fails with the unsupported-transport error and makes no filesystem changes

#### Scenario: Malformed source or reference rejected
- **WHEN** the specification source is NULL, shorter than 9 bytes, missing the `github://` prefix, or has a payload that is not exactly `owner/repo` with non-empty segments containing no `/` or `@`, is `.` or `..`, or contains characters outside `[A-Za-z0-9._-]`; or the reference field fails the shared reference-format validation or is longer than 255 bytes
- **THEN** the installer fails with the invalid-specification error before any network or filesystem access

#### Scenario: Malformed direct-structure fields rejected
- **WHEN** an owner or repo segment exceeds 255 bytes, `has_ref` is inconsistent with `ref` in either direction (`has_ref == 1` with `ref == NULL` or `ref_length == 0`, or `has_ref == 0` with non-NULL non-zero-length `ref`), or `has_digest` is set with a digest that is not exactly 64 lowercase hexadecimal characters (uppercase hexadecimal is rejected for direct structures)
- **THEN** the installer fails with the invalid-specification error before any network or filesystem access

#### Scenario: Null arguments rejected
- **WHEN** the specification, name, result, or required internal seam argument is NULL
- **THEN** the installer fails with the null-argument error without network or filesystem access

#### Scenario: Invalid dependency name rejected
- **WHEN** the dependency name is empty, `.`, `..`, over 255 bytes, contains a separator or forbidden character, starts with `.fun-` (ASCII case-insensitive), or is invalid UTF-8
- **THEN** the installer fails with the invalid-name error before any network or filesystem access

### Requirement: GitHub reference resolution
A specification with no reference or the reference `latest` SHALL resolve the newest release from the GitHub releases/latest endpoint and use its `tag_name` as the resolved tag. A reference of exactly 40 hexadecimal characters, in either letter case, SHALL be a commit hash fetched directly without any release lookup and normalized to lowercase in the request path. Any other reference SHALL be treated as a tag.

#### Scenario: Absent reference resolves latest release
- **WHEN** `github://owner/repo` is installed
- **THEN** the installer requests the releases/latest metadata for `owner/repo` and uses the returned `tag_name` as the resolved tag

#### Scenario: Latest reference resolves latest release
- **WHEN** `github://owner/repo@latest` is installed
- **THEN** the installer requests the releases/latest metadata for `owner/repo` and uses the returned `tag_name` as the resolved tag

#### Scenario: Tag reference fetched as tag
- **WHEN** `github://owner/repo@v1.2.3` or `github://owner/repo@release/1.2` is installed
- **THEN** the installer performs no release lookup and fetches the tag archive for that reference

#### Scenario: Commit hash fetched directly without release lookup
- **WHEN** a specification with a 40-hexadecimal-character reference, in either letter case, is installed
- **THEN** the installer treats it as a commit hash, performs no release metadata request, and fetches the commit archive using the lowercase 40-hex hash path

#### Scenario: Invalid resolved tag rejected
- **WHEN** the latest release metadata returns a `tag_name` that is empty, longer than 255 bytes, or failing the shared reference-format validation
- **THEN** the installer fails with the release-metadata error without requesting an archive

### Requirement: Resolved tag reporting
The installer SHALL report the resolved tag through its result. For absent or `latest` references the reported tag SHALL be the release tag returned by metadata; for explicit tag references it SHALL be the given reference; for 40-hex commit references it SHALL be empty. On failure the reported tag SHALL be empty.

#### Scenario: Latest install reports resolved tag
- **WHEN** `github://owner/repo@latest` resolves release tag `v0.2.0` and installs successfully
- **THEN** the result reports resolved tag `v0.2.0`

#### Scenario: Explicit tag install reports tag
- **WHEN** `github://owner/repo@v1.2.3` installs successfully
- **THEN** the result reports resolved tag `v1.2.3`

#### Scenario: Commit install reports no tag
- **WHEN** a 40-hex commit reference installs successfully
- **THEN** the result reports an empty resolved tag

#### Scenario: Failed install reports no tag
- **WHEN** an install fails at resolution, download, verification, decompression, extraction, or swap
- **THEN** the result reports an empty resolved tag

### Requirement: GitHub request endpoints
Metadata requests SHALL use HTTPS host `api.github.com` with path `/repos/<owner>/<repo>/releases/latest`. Tag archives SHALL use HTTPS host `codeload.github.com` with path `/<owner>/<repo>/tar.gz/refs/tags/<percent-encoded-tag>`. Commit archives SHALL use HTTPS host `codeload.github.com` with path `/<owner>/<repo>/tar.gz/<lowercase-40-hex-sha>`. Owner and repo remain restricted ASCII path segments.

#### Scenario: Latest metadata endpoint
- **WHEN** latest resolution requests release metadata for `nebojsa-simic/fundamental`
- **THEN** the request target is host `api.github.com`, path `/repos/nebojsa-simic/fundamental/releases/latest`

#### Scenario: Tag archive endpoint
- **WHEN** tag `v0.2.0` of `nebojsa-simic/fundamental` is downloaded
- **THEN** the request target is host `codeload.github.com`, path `/nebojsa-simic/fundamental/tar.gz/refs/tags/v0.2.0`

#### Scenario: Commit archive endpoint
- **WHEN** commit `cf640c350e5692ddd0b244b204b7d1d5ff850ed1` of `nebojsa-simic/fundamental-cli` is downloaded
- **THEN** the request target is host `codeload.github.com`, path `/nebojsa-simic/fundamental-cli/tar.gz/cf640c350e5692ddd0b244b204b7d1d5ff850ed1`

### Requirement: Tag and commit request path encoding
Tag bytes in codeload paths SHALL be percent-encoded: ASCII `A-Za-z0-9-._` and `/` SHALL be emitted verbatim and every other byte, including `%`, `#`, `"`, and non-ASCII UTF-8 bytes, SHALL be encoded as `%XX` with uppercase hexadecimal digits. 40-hex commit hashes SHALL be converted to lowercase in the request path. The reported resolved tag SHALL remain the original unencoded bytes.

#### Scenario: Unreserved tag bytes preserved
- **WHEN** tag `v1.2.3` or `release/1.2` of `owner/repo` is downloaded
- **THEN** the request path contains `/owner/repo/tar.gz/refs/tags/v1.2.3` or `/owner/repo/tar.gz/refs/tags/release/1.2` unchanged

#### Scenario: Reserved and non-ASCII tag bytes encoded
- **WHEN** a resolved tag of `owner/repo` is `v1%2#x"y` or contains UTF-8 bytes such as `é` (`0xC3 0xA9`)
- **THEN** the request path encodes them in the tag segment of `/owner/repo/tar.gz/refs/tags/` as `v1%252%23x%22y` and `%C3%A9` respectively and the result reports the original unencoded tag bytes

#### Scenario: Uppercase commit hash normalized in path
- **WHEN** a specification with uppercase 40-hex commit reference `CF640C350E5692DDD0B244B204B7D1D5FF850ED1` is installed
- **THEN** the request path uses the lowercase hash under `/<owner>/<repo>/tar.gz/` and the resolved tag result is empty

### Requirement: No git executable or process spawn
GitHub dependency installation SHALL NOT invoke a git executable, call process-spawn/command APIs, or spawn any child process for resolution, download, verification, or extraction. All network access SHALL use the CLI's vendored HTTPS stack and all archive work SHALL occur in-process.

#### Scenario: Install completes in-process
- **WHEN** a GitHub dependency is installed using the default or injected transport with no git executable available
- **THEN** resolution, metadata parsing, download, digest verification, decompression, tar extraction, and staged swap occur in-process with no git or other child process launched

#### Scenario: Source hygiene audit passes
- **WHEN** the GitHub module sources and headers are audited for process-spawn and command APIs such as `fun_process_spawn`, `system`, `popen`, `CreateProcess`, `fork`, and `exec`
- **THEN** no such references exist, and injected-transport tests complete without launching a child process

### Requirement: Bounded HTTP retries
Each HTTP request SHALL make at most 6 attempts with a 30-second timeout per attempt. Retries SHALL occur only for failed transport attempts. An HTTP response with a non-200 status SHALL not be retried. When all attempts fail, the request SHALL fail with the network error.

#### Scenario: Transient transport failure retried
- **WHEN** the first two transport attempts fail and the third returns a complete HTTP 200 response
- **THEN** the request succeeds after exactly three attempts

#### Scenario: Retry bound exhausted
- **WHEN** every transport attempt fails
- **THEN** the request stops after exactly six attempts and fails with the network error

#### Scenario: HTTP error status not retried
- **WHEN** an archive request returns HTTP 404
- **THEN** the request fails with the download error after one attempt and is not retried

### Requirement: Response size caps during fetch
Release metadata responses SHALL be capped at 256 KiB and downloaded compressed archives SHALL be capped at 64 MiB. Exceeding either cap SHALL fail with the release-metadata error for metadata or the archive-too-large error for archives before digest verification, decompression, staging, or extraction, leaving `vendor/` untouched.

#### Scenario: Compressed archive exceeds cap
- **WHEN** the archive response exceeds the 64 MiB compressed cap
- **THEN** the install fails with the archive-too-large error before digest verification, decompression, staging, extraction, or changes to `vendor/`

#### Scenario: Metadata response exceeds cap
- **WHEN** the release metadata response exceeds the 256 KiB metadata cap
- **THEN** the install fails with the release-metadata error without an archive request or changes to `vendor/`

#### Scenario: Compressed cap checked before digest
- **WHEN** the compressed archive response exceeds the cap and the specification digest is also wrong
- **THEN** the install fails with the archive-too-large error rather than digest-mismatch

### Requirement: Bounded decompression and decompressed cap
After digest verification and before staging or extraction, the installer SHALL bound gzip decompression to a 256 MiB decompressed cap, treating the gzip ISIZE field only as a hint. A hinted ISIZE above the cap SHALL fail archive-too-large without allocating above the cap; actual decompressed output exceeding the cap SHALL fail archive-too-large; any gzip CRC, size, invalid, truncated, or trailer ISIZE mismatch failure SHALL fail archive-invalid.

#### Scenario: Actual decompressed output exceeds cap
- **WHEN** a gzip archive with a matching or absent digest decompresses to more than the 256 MiB decompressed cap (tested with injected small limits)
- **THEN** the install fails with the archive-too-large error before staging or extraction and leaves `vendor/` untouched

#### Scenario: Forged small ISIZE with actual output over cap
- **WHEN** a gzip archive's ISIZE hints a size under the cap but actual decompression exceeds the cap
- **THEN** the bounded decompression stops at the cap and the install fails with the archive-too-large error without allocating above the cap

#### Scenario: Forged ISIZE mismatch fails invalid archive
- **WHEN** a gzip archive's ISIZE is forged to a different value within the cap while the actual decompressed output is within the cap
- **THEN** decompression fails the gzip trailer ISIZE check with the invalid-archive error before staging or extraction, leaving `vendor/` untouched (never succeeds)

#### Scenario: Hinted ISIZE above cap
- **WHEN** a gzip archive's ISIZE field is greater than the decompressed cap
- **THEN** the install fails with the archive-too-large error without allocating a buffer above the cap and without extraction

#### Scenario: Digest verified before decompressed cap
- **WHEN** a specification has a mismatching digest and the archive's decompressed output would exceed the cap
- **THEN** the install fails with the digest-mismatch error without decompressing, staging, or extracting

### Requirement: Release metadata failure handling
Metadata resolution SHALL use the existing fundamental JSON query API as-is to obtain `tag_name` as a string token without a local parser or unescaper. A query failure, missing or non-string value, empty value, value longer than 255 bytes, or value failing shared reference validation (including raw escaped bytes containing backslash) SHALL fail with the release-metadata error without an archive request.

#### Scenario: Missing release metadata
- **WHEN** the releases/latest request returns HTTP 404
- **THEN** the install fails with the release-metadata error, makes no archive request, and leaves `vendor/` untouched

#### Scenario: Metadata query failure
- **WHEN** the metadata body causes the fundamental JSON query for `tag_name` to fail on a genuine query-error fixture such as an unterminated `tag_name` string (`{"tag_name":"v1`)
- **THEN** the install fails with the release-metadata error without an archive request

#### Scenario: Missing, wrong-type, missing-value, empty, or overlong tag_name
- **WHEN** the metadata lacks `tag_name`, has a non-string `tag_name` (including the missing-value form `{"tag_name":}`, where the tokenizer returns a non-string object-end token), has an empty `tag_name`, or has a `tag_name` longer than 255 bytes
- **THEN** the install fails with the release-metadata error without an archive request

#### Scenario: Raw escaped tag_name bytes rejected without unescaping
- **WHEN** the metadata contains a `tag_name` with raw backslash escape bytes such as `v1.0\"rc\"\u002d1`
- **THEN** the query copies the raw bytes as-is without JSON unescaping, shared reference validation rejects the backslash, and the install fails with the release-metadata error without an archive request

#### Scenario: Reference-invalid resolved tag rejected
- **WHEN** the obtained `tag_name` fails the shared reference-format validation
- **THEN** the install fails with the release-metadata error without requesting an archive

### Requirement: Optional SHA-256 digest verification
When the specification carries a SHA-256 digest, the installer SHALL compute SHA-256 over the downloaded compressed archive bytes and compare it with the normalized lowercase digest after compressed fetch caps and before decompression, staging, or extraction. A mismatch SHALL fail with digest-mismatch and leave `vendor/` untouched. An absent digest SHALL skip verification.

#### Scenario: Matching digest accepted
- **WHEN** the specification includes a digest equal to the SHA-256 of the downloaded archive bytes
- **THEN** verification passes and installation proceeds to bounded decompression and extraction

#### Scenario: Mismatching digest rejected before staging
- **WHEN** the specification includes a digest that differs from the SHA-256 of the downloaded archive bytes
- **THEN** the install fails with the digest-mismatch error, creates no staging directory, performs no decompression or extraction, and leaves any existing `vendor/<name>` unchanged

#### Scenario: Absent digest skips verification
- **WHEN** the specification has no digest
- **THEN** the installer does not verify a digest and proceeds to bounded decompression and extraction

#### Scenario: Digest checked before archive parsing
- **WHEN** a specification with a mismatching digest receives archive bytes that are not a valid gzip/tar archive
- **THEN** the install fails with the digest-mismatch error rather than the invalid-archive error

### Requirement: Filtered archive extraction
The installer SHALL extract only entries whose mapped path after stripping the single archive top-level folder begins with `arch/`, `include/`, or `src/`; other entries SHALL be ignored. The filter applies before unsafe-path validation: traversal outside selected prefixes is ignored, while selected entries with unsafe mapped paths fail archive-invalid. Non-regular/non-directory entries are skipped; malformed gzip/tar or extractor failure fails archive-invalid with no partial install.

#### Scenario: Only dependency directories extracted
- **WHEN** an archive with top-level folder `repo-1.0/` contains `arch/`, `include/`, `src/`, `docs/`, and `README.md`
- **THEN** `vendor/<name>` contains only the extracted `arch/`, `include/`, and `src/` trees with the top-level folder stripped, the installer-written `VERSION` file, and no other archive entries

#### Scenario: Symlinks and special entries skipped
- **WHEN** the archive contains a symlink or other non-regular, non-directory entry under the selected directories
- **THEN** extraction skips that entry and creates no symlink or special entry

#### Scenario: Selected unsafe archive path rejected
- **WHEN** an archive entry whose mapped path is under a selected prefix contains parent traversal escaping staging, such as `top/src/../../evil`
- **THEN** extraction fails with the invalid-archive error, removes staging, and leaves any existing destination unchanged

#### Scenario: Traversal outside selected prefixes ignored
- **WHEN** an archive contains a traversal entry whose mapped path is outside `arch/`, `include/`, and `src/`, such as `top/../evil`
- **THEN** the filter ignores it, no file is written outside staging, and installation proceeds with the selected entries

#### Scenario: Malformed archive rejected
- **WHEN** the downloaded bytes are not valid gzip or not a valid tar archive
- **THEN** the install fails with the invalid-archive error, creates no partial destination, and leaves any existing destination unchanged

### Requirement: Staged installation and rollback
The installer SHALL extract into a bounded staging directory inside `vendor/` and place the tree at `vendor/<name>` only after complete download, verification, decompression, and extraction succeed, creating `vendor/` if absent and using the shared name validation, staging/backup naming, swap, rollback, and cleanup semantics. Any failure SHALL keep an existing destination unchanged, remove staging, and leave no partial install.

#### Scenario: Install into a new destination
- **WHEN** `vendor/<name>` does not exist and download, verification, decompression, and extraction succeed
- **THEN** `vendor/<name>` contains the extracted tree and no staging or backup directories remain in `vendor/`

#### Scenario: Replace an existing destination
- **WHEN** `vendor/<name>` is an existing real directory and the new archive extracts successfully
- **THEN** `vendor/<name>` contains the new tree, files unique to the old tree are gone, and no staging or backup directory remains

#### Scenario: Failure preserves existing destination
- **WHEN** download, verification, decompression, archive parsing, extraction, or a controlled swap fails while `vendor/<name>` exists
- **THEN** the old `vendor/<name>` tree is intact, staging is removed, and the failure error is returned

#### Scenario: Rollback failure preserves recognizable backup
- **WHEN** moving staging to `vendor/<name>` fails after the old destination moved to backup and renaming the backup back also fails
- **THEN** the install fails with the rollback-failed error, the old tree remains at its recognizable `.fun-backup-<h>-<n>` path, and staging cleanup is attempted

### Requirement: Manifest untouched
The GitHub installer SHALL NOT read, create, modify, or delete `fun.ini` or any dependency manifest, and SHALL NOT require a manifest to exist. Success and failure SHALL leave any existing manifest byte-for-byte unchanged and SHALL NOT create one when absent.

#### Scenario: Failure preserves manifest
- **WHEN** a GitHub install fails at any stage while a `fun.ini` exists
- **THEN** the manifest contents are byte-for-byte unchanged

#### Scenario: Success does not create a manifest
- **WHEN** a GitHub install succeeds in a directory without `fun.ini`
- **THEN** no manifest is created and no existing manifest is modified

### Requirement: Error reporting and dependency diagnostics
The module SHALL provide stable, non-empty, pairwise-distinct messages for every result code including success. Diagnostic formatting accepts an error, dependency name, and output buffer: NULL name or output returns null-argument; zero-sized or too-small output returns buffer-too-small writing nothing; otherwise it writes a NUL-terminated message naming the dependency, escaping ASCII control bytes below 0x20 and 0x7F as `\xNN` and emitting valid UTF-8 bytes at or above 0x80 verbatim.

#### Scenario: Message for every result code
- **WHEN** messages are requested for every result code including success
- **THEN** each message is non-empty and all messages are pairwise distinct

#### Scenario: Digest mismatch diagnostic names dependency
- **WHEN** installation of dependency `mylib` fails with a digest mismatch
- **THEN** the formatted diagnostic includes `mylib` and identifies the digest mismatch

#### Scenario: Null diagnostic arguments rejected
- **WHEN** diagnostic formatting is called with a NULL dependency name or NULL output buffer
- **THEN** it returns the null-argument error and performs no write

#### Scenario: Zero-sized or too-small diagnostic buffer
- **WHEN** diagnostic formatting is called with `output_size` zero or a buffer smaller than the message plus terminator
- **THEN** it returns the buffer-too-small error and writes no bytes

#### Scenario: Control bytes escaped and UTF-8 preserved
- **WHEN** the dependency name contains ASCII control bytes such as `0x01`, CR, or `0x7F`, or valid non-ASCII UTF-8 such as `café`
- **THEN** control bytes are escaped as `\xNN` in the diagnostic while valid UTF-8 bytes are emitted verbatim

### Requirement: Platform parity
Windows and Linux SHALL exhibit identical observable behavior and error categories for equivalent valid inputs, including specification/name validation, reference resolution request targets, retry bounds, size caps, bounded decompression, digest verification, extraction filtering, staged replacement and rollback, resolved-tag reporting, and diagnostics.

#### Scenario: Validation and digest error parity
- **WHEN** equivalent malformed specifications, invalid names, or digest mismatches are supplied on Windows and on Linux
- **THEN** both platforms return the same error categories and leave `vendor/` unchanged

#### Scenario: Extraction and swap parity
- **WHEN** the same archive fixture is installed over an existing destination on Windows and on Linux
- **THEN** both platforms extract the same filtered tree, replace only after staging succeeds, and preserve the old destination on controlled swap failure

### Requirement: Archive digest reporting

The GitHub installer SHALL report the SHA-256 digest of the downloaded compressed archive in its result as 64 lowercase hexadecimal characters terminated by NUL, whether or not the specification supplied a digest. The result's resolved tag and archive digest SHALL both be cleared at entry so failures at any stage report empty values, and both SHALL be populated only after a successful install.

#### Scenario: Successful install without supplied digest reports computed digest

- **WHEN** `github://owner/repo@v1.2.3` installs successfully and the downloaded archive bytes hash to the lowercase digest `9f2c...`
- **THEN** the result reports resolved tag `v1.2.3` and archive digest `9f2c...`

#### Scenario: Successful install with supplied digest reports matching computed digest

- **WHEN** a specification with a valid uppercase digest is installed and the computed archive digest matches after normalization
- **THEN** the result reports the lowercase 64-hex archive digest and verification succeeds

#### Scenario: Commit archive install reports digest and empty tag

- **WHEN** a 40-hex commit reference installs successfully
- **THEN** the result reports an empty resolved tag and the lowercase 64-hex archive digest

#### Scenario: Every failure clears digest and tag

- **WHEN** installation fails at resolution, metadata, download, compressed-size cap, digest verification, decompression, archive parsing, extraction, or swap, or when required arguments or specification fields are invalid
- **THEN** the result reports an empty resolved tag and an empty archive digest even when the result previously held stale values

#### Scenario: Successful latest resolution reports digest of fetched archive

- **WHEN** an absent or `latest` reference resolves tag `v2.0.0` and the fetched release archive installs successfully
- **THEN** the result reports resolved tag `v2.0.0` and the lowercase 64-hex digest of that fetched archive
