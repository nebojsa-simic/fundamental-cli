# Spec Delta

## MODIFIED Requirements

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
