# source-scanning Specification

## Purpose

Documents how source discovery scans every real vendor dependency directory for build generation and fails explicitly instead of truncating or dropping sources.

## ADDED Requirements

### Requirement: Vendor directory source discovery
The system SHALL discover C sources in `src/` and `arch/` of every real vendor directory under `vendor/` using the same platform and ISA selection rules as the project, preserving `vendor/fundamental`. A missing or non-directory `vendor` root SHALL scan zero vendors and succeed; a real vendor root SHALL skip non-directory entries and names starting `.fun-` matched ASCII case-insensitively while including dot-prefixed directories such as `.hidden`; listing failure SHALL fail scanning.

#### Scenario: Multiple vendor directories scanned
- **WHEN** `vendor/alpha` and `vendor/beta` each contain `src/` and `arch/` C sources
- **THEN** the scan includes each vendor's `src/` sources and its platform-appropriate `arch/` sources using the selected CPU ISA rules

#### Scenario: Fundamental vendor still scanned
- **WHEN** `vendor/fundamental` exists with its `src/` and `arch/` trees
- **THEN** its sources are discovered with the same selection rules as before

#### Scenario: Missing or non-directory vendor root succeeds
- **WHEN** `vendor` does not exist or exists as a regular file, symbolic link, or reparse point
- **THEN** scanning succeeds with zero vendors and no error

#### Scenario: Internal entries skipped and dot-prefixed included
- **WHEN** `vendor/` contains `.fun-stage-*` or `.fun-backup-*` directories, a real directory named `.Fun-lib`, and a real directory named `.hidden` containing C sources
- **THEN** the `.fun-` entries matched ASCII case-insensitively and non-directory entries are skipped and their sources excluded, while `.hidden` is scanned and included

#### Scenario: Listing a real vendor directory fails explicitly
- **WHEN** the vendor root is a real directory but directory listing fails with an I/O or access error
- **THEN** scanning sets a non-empty sanitized error message and fails without reading partial vendor contents

### Requirement: Explicit scan capacity failures
Scanning SHALL fail with a non-empty sanitized error message rather than truncating or dropping sources when vendor count exceeds 32, selected source count exceeds 256, ISA-specific source count exceeds 8, any ISA object name reaches 256 bytes, a source path reaches 512 bytes, or path storage exceeds 16384 bytes. Listing overflow of the fixed 4096-byte buffer and listing I/O errors SHALL also fail explicitly; absent optional `src/` or `arch/` directories are skipped.

#### Scenario: Vendor directory count overflow
- **WHEN** a project contains 33 real vendor dependency directories `vendor/v00` through `vendor/v32`
- **THEN** scanning fails with a non-empty sanitized error message rather than scanning only the first 32

#### Scenario: Selected source count overflow
- **WHEN** a project and its vendors contain 257 short selected C sources
- **THEN** scanning fails with a non-empty sanitized error message rather than dropping sources after 256

#### Scenario: ISA source count overflow
- **WHEN** project and vendor `arch/math` trees select 9 or more short ISA-specific sources
- **THEN** scanning fails with a non-empty sanitized error message rather than dropping ISA sources

#### Scenario: Listing buffer overflow fails explicitly
- **WHEN** a scanned directory contains enough entries that the fixed 4096-byte listing buffer overflows
- **THEN** scanning sets a non-empty sanitized error message instead of silently dropping that directory's sources

#### Scenario: Missing optional source directories skipped
- **WHEN** the project or a vendor has no `src/` or `arch/` directory
- **THEN** scanning skips that genuinely absent optional directory without setting an error
