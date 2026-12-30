# dependency-install-marker Specification

## Purpose

Defines the per-dependency installed-state marker file that records the canonical specification an installed vendor copy was verified for, and how installed, missing, and mismatch states are derived from it without adding a second parser.

## ADDED Requirements

### Requirement: Marker location and content
Each installed dependency SHALL have a regular file `.fun-installed` directly inside `vendor/<name>` whose content is exactly the canonical rendered specification bytes: lowercase digest, no trailing newline, no NUL, length 1 to 2048 bytes. The marker SHALL be written with truncation only after a successful install and only inside a real destination directory, without following links or reparse points. A failed install SHALL write no marker and preserve existing directory and marker.

#### Scenario: Marker contains exact canonical specification bytes
- **WHEN** dependency `shared` is successfully installed from canonical specification `file://../shared`
- **THEN** `vendor/shared/.fun-installed` exists as a regular file whose exact bytes are `file://../shared` with no trailing newline or NUL

#### Scenario: Existing marker content is truncated
- **WHEN** a previous install left a longer `.fun-installed` file inside the destination and a later install succeeds for a shorter canonical specification
- **THEN** the marker contains only the new canonical specification bytes with no stale suffix

#### Scenario: Marker not written after failed install
- **WHEN** verification or installation of a dependency fails
- **THEN** the command writes no marker for that dependency and any existing installed directory and marker remain unchanged

#### Scenario: Marker requires a real destination directory
- **WHEN** marker writing is requested while `vendor/<name>` is missing, is not a directory, or is a symbolic link or reparse point
- **THEN** the write fails without creating a marker file or modifying anything outside a real destination directory

### Requirement: Marker specification length validation
Marker write and check SHALL validate canonical specification length 1 to 2048 bytes before any filesystem work, rejecting length 0 or greater than 2048 with a distinct invalid-specification error whose message identifies the specification length rather than an invalid path. Invalid-name and invalid-path errors SHALL remain distinct.

#### Scenario: Length zero or oversized canonical specification rejected
- **WHEN** marker write or check is called with a canonical specification length of 0 or 2049 bytes
- **THEN** it returns the invalid-specification error, emits no path-invalid message, and makes no filesystem changes or state report

#### Scenario: Invalid path and name keep their errors
- **WHEN** marker write or check is called with an invalid dependency name or an invalid raw marker path and a valid specification length
- **THEN** it returns the invalid-name or invalid-path result rather than the invalid-specification error

### Requirement: Marker-derived installed state
Installed state SHALL be derived by byte-for-byte comparison of marker content with the canonical rendered manifest specification, without tree hashing, marker parsing, newline stripping, or case folding. State SHALL be `installed` when `vendor/<name>` is a real directory and bytes match, `missing` when that path is absent or not a real directory, and `mismatch` otherwise, including absent, oversized, unreadable, linked, or different markers.

#### Scenario: Matching marker reports installed
- **WHEN** `vendor/shared` is a real directory whose `.fun-installed` bytes equal the canonical manifest specification
- **THEN** the dependency state is `installed`

#### Scenario: Absent vendor directory reports missing
- **WHEN** `vendor/shared` does not exist or is a regular file or link instead of a real directory
- **THEN** the dependency state is `missing` and the entry is not followed or read

#### Scenario: Absent or different marker reports mismatch
- **WHEN** `vendor/shared` is a real directory but `.fun-installed` is absent, larger than 2048 bytes, unreadable, linked, or contains different bytes
- **THEN** the dependency state is `mismatch`

#### Scenario: Canonical digest comparison ignores manifest casing
- **WHEN** the manifest stores a valid dependency specification with an uppercase digest and the marker contains the same specification with the lowercase canonical digest
- **THEN** the byte comparison against the canonical rendered manifest specification reports `installed`
