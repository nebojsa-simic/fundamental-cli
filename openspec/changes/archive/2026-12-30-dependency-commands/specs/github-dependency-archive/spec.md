# github-dependency-archive Specification

## ADDED Requirements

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
