# dependency-install-marker Specification

## Purpose

Defines the per-dependency installed-state marker file that records the canonical specification an installed vendor copy was verified for, and how installed, missing, and mismatch states are derived from it without adding a second parser.

## ADDED Requirements

### Requirement: Marker file location and content

Each installed dependency SHALL have a regular file named `.fun-installed` directly inside `vendor/<name>`. Its content SHALL be exactly the canonical rendered dependency specification bytes: UTF-8/ASCII, lowercase digest, no trailing newline and no NUL terminator, length 1 to 2048 bytes. The marker SHALL be written after a successful install with truncation, only inside a real `vendor/<name>` directory, without following symbolic links or reparse points.

#### Scenario: Marker contains exact canonical specification bytes

- **WHEN** dependency `shared` is successfully installed from canonical specification `file://../shared`
- **THEN** `vendor/shared/.fun-installed` exists as a regular file whose exact bytes are `file://../shared` with no trailing newline or NUL

#### Scenario: Existing marker content is truncated

- **WHEN** a source tree or previous install left a longer `.fun-installed` file inside the destination and a later install succeeds for a shorter canonical specification
- **THEN** the marker contains only the new canonical specification bytes with no stale suffix

#### Scenario: Marker not written after failed install

- **WHEN** verification or installation of a dependency fails
- **THEN** the command writes no marker for that dependency and any existing installed directory and marker remain unchanged by the installer rollback

#### Scenario: Marker requires a real destination directory

- **WHEN** marker writing is requested while `vendor/<name>` is missing, is not a directory, or is a symbolic link or reparse point
- **THEN** the write fails with the marker not-installed result, creates no marker file, and does not create or modify anything outside a real destination directory

### Requirement: Marker canonical specification length validation

Marker write and check SHALL validate canonical specification length 1 to 2048 bytes before any filesystem work, rejecting length 0 or greater than 2048 with a distinct invalid-specification error whose message identifies the specification length rather than an invalid path. Path and name validation failures SHALL keep their distinct path and name error results.

#### Scenario: Length zero or oversized canonical specification rejected

- **WHEN** marker write or check is called with a canonical specification length of 0 or 2049 bytes
- **THEN** it returns the invalid-specification error, emits no path-invalid message, and makes no filesystem changes or state report

#### Scenario: Invalid specification message is distinct

- **WHEN** error messages are requested for the marker error results
- **THEN** the invalid-specification message is non-empty and distinct from the invalid-path and path-too-long messages, and every marker error result has a stable distinct message

#### Scenario: Invalid path and name keep their errors

- **WHEN** marker write or check is called with an invalid dependency name or an invalid raw marker path and a valid specification length
- **THEN** it returns the invalid-name or invalid-path result rather than the invalid-specification error

### Requirement: Marker path handling supports long dependency names

Marker writing, reading, and state checks SHALL handle the full valid dependency name range up to 255 bytes on both Windows and Linux without truncating or rejecting `vendor/<name>/.fun-installed`, using raw-path file operations with no-follow semantics. A marker path that is a symbolic link or reparse point SHALL be rejected or reported as mismatch without following or modifying its target.

#### Scenario: 255-byte dependency name marker works on Windows and Linux

- **WHEN** a dependency with a valid 255-byte name is installed or checked on Windows or Linux
- **THEN** the marker is written at `vendor/<255-byte name>/.fun-installed` with the exact canonical bytes, marker check reports `installed` for a matching marker, and no path truncation or `MAX_PATH` failure occurs

#### Scenario: Long-name dependency installs and lists as installed

- **WHEN** a dependency with a valid 255-byte name is installed into a scratch project with the real default platform copy operations
- **THEN** installation succeeds with the marker present and `fun list` prints the 255-byte name row with state `installed`

#### Scenario: Marker file symlink or reparse point is not followed

- **WHEN** `vendor/<name>` is a real directory and `vendor/<name>/.fun-installed` is a symbolic link or reparse point to another file, or the marker write target is such a link
- **THEN** marker check reports `mismatch` without inspecting the link target and marker write fails without modifying the link or its target

### Requirement: Installed state comparison

Installed state SHALL be derived by byte-for-byte comparison between marker content and the canonical rendered manifest specification, with no tree hashing, marker parsing, newline stripping, or case folding. State is `installed` when `vendor/<name>` is a real directory and bytes match, `missing` when that path is absent or not a real directory, and `mismatch` otherwise, including absent, oversized, unreadable, or different markers.

#### Scenario: Matching marker reports installed

- **WHEN** `vendor/shared` is a real directory whose `.fun-installed` bytes equal the canonical manifest specification
- **THEN** the dependency state is `installed`

#### Scenario: Absent vendor directory reports missing

- **WHEN** `vendor/shared` does not exist or is a regular file or symlink instead of a real directory
- **THEN** the dependency state is `missing` and the entry is not followed or read

#### Scenario: Absent marker reports mismatch

- **WHEN** `vendor/shared` is a real directory but `.fun-installed` does not exist
- **THEN** the dependency state is `mismatch`

#### Scenario: Different marker content reports mismatch

- **WHEN** `.fun-installed` contains a different specification value or extra trailing bytes
- **THEN** the dependency state is `mismatch`

#### Scenario: Unreadable or oversized marker reports mismatch

- **WHEN** `.fun-installed` cannot be opened for reading or is larger than 2048 bytes
- **THEN** the dependency state is `mismatch` and the command does not crash or parse the content

#### Scenario: Canonical digest comparison ignores manifest casing

- **WHEN** the manifest stores a valid dependency specification with an uppercase digest and the marker contains the same specification with the lowercase canonical digest
- **THEN** the byte comparison against the canonical rendered manifest specification reports `installed`

#### Scenario: Marker comparison requires a real dependency directory

- **WHEN** `vendor/<name>` is a Windows junction or reparse point or a Linux symbolic link to a directory containing `.fun-installed`
- **THEN** the dependency state is `missing` and the linked content is not inspected
