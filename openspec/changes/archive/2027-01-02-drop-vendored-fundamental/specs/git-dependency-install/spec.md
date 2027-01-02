# Spec Delta

## MODIFIED Requirements

### Requirement: Filtered archive extraction and archive bounds
The exported tar SHALL be read in-process without top-level folder stripping and extracted only for repository-relative paths beginning `arch/`, `include/`, or `src/`; other entries SHALL be ignored, symlinks and special entries skipped, and unsafe selected paths rejected as invalid-archive. Exported archives exceeding the 256 MiB cap SHALL fail archive-too-large before extraction; malformed tar or extractor failure SHALL fail archive-invalid; unreadable exports SHALL fail I/O.

#### Scenario: Only selected directories extracted
- **WHEN** the exported archive contains `arch/`, `include/`, `src/`, `docs/`, and `README.md`
- **THEN** `vendor/<name>` contains the extracted `arch/`, `include/`, and `src/` entries with their repository-relative paths, the installer-written `VERSION` file, and the other entries ignored

#### Scenario: Symlinks and special entries skipped
- **WHEN** the exported archive contains a symlink or other non-regular, non-directory entry under a selected prefix
- **THEN** extraction skips that entry and creates no symlink or special entry

#### Scenario: Selected unsafe path rejected
- **WHEN** a selected archive entry contains parent traversal escaping staging such as `src/../../evil`
- **THEN** extraction fails with archive-invalid, staging is removed, and any existing destination is unchanged

#### Scenario: Traversal outside selected prefixes ignored
- **WHEN** an archive entry outside `arch/`, `include/`, and `src/` contains parent traversal such as `../evil`
- **THEN** the filter ignores it, nothing is written outside staging, and the install proceeds with selected entries

#### Scenario: Archive over size cap rejected
- **WHEN** the exported archive size exceeds the configured archive cap, tested with a small injected cap or a bounded real fixture
- **THEN** the install fails with archive-too-large before tar parsing or extraction and leaves `vendor/` unchanged

#### Scenario: Missing or unreadable export fails I/O
- **WHEN** the archive command reports success but the exported tar file is missing or cannot be opened or read
- **THEN** the install fails with I/O, removes staging, and preserves any existing destination

#### Scenario: Malformed archive rejected
- **WHEN** the exported bytes are not a valid tar archive or the extractor fails
- **THEN** the install fails with archive-invalid, removes staging, and preserves any existing destination

### Requirement: Staged temporary workspace and clean installed tree
Installation SHALL create its temporary git repository and exported tar only inside the hidden staging directory `vendor/.fun-stage-...` and SHALL remove them after extraction. The final installed `vendor/<name>` SHALL contain no `.git` metadata, no temporary archive, and no other temporary files.

#### Scenario: Installed directory has no git metadata
- **WHEN** any tag, branch, commit-pin, or absent-reference dependency installs successfully
- **THEN** the `vendor/<name>` tree contains the extracted `arch/`, `include/`, and `src/` entries, the installer-written `VERSION` file, and no `.git` directory, git file, staging artifact, or exported tar

#### Scenario: Temporary files removed before swap
- **WHEN** extraction succeeds and staging is swapped into `vendor/<name>`
- **THEN** the temporary git repository and exported tar no longer exist in `vendor/`, the destination, or staging

#### Scenario: Windows git temporary repository removed
- **WHEN** on Windows a real git install succeeds or fails after creating a temporary repository containing read-only git loose objects inside staging
- **THEN** cleanup clears read-only attributes, removes the temporary repository and staging, and leaves no `.git` or temporary files

#### Scenario: Replace existing destination
- **WHEN** `vendor/<name>` is an existing real directory and the new git install succeeds
- **THEN** `vendor/<name>` contains the new tree, files unique to the old tree are gone, no staging directory remains, and the old backup is removed when best-effort backup deletion succeeds

#### Scenario: Backup deletion failure after successful swap
- **WHEN** the new destination installs successfully but deleting the old `.fun-backup-<h>-<n>` backup fails
- **THEN** the install reports success with the new destination present and the leftover backup remains recognizable under its `.fun-backup-<h>-<n>` name
