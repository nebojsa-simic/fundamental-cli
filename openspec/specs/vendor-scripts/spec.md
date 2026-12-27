# vendor-scripts Specification

## Purpose

Defines how the repository's developer scripts copy the sibling fundamental library into `vendor/fundamental/` on Linux/Git Bash and Windows, including source validation, copy verification, stale-file behavior, and failure reporting.

## Requirements

### Requirement: Shell vendor script uses explicit paths from its own location
`vendor-fundamental.sh` SHALL stop at the first failing command, resolve the repository root from the script's own location rather than the caller's working directory, copy only into explicit destination directories `vendor/fundamental/arch`, `vendor/fundamental/src`, `vendor/fundamental/include`, and `vendor/fundamental/.opencode/skills`, and never target destination paths containing a carriage return.

#### Scenario: Fresh Windows clone vendors into the real destination tree
- **WHEN** `vendor-fundamental.sh` from a fresh Windows clone with `core.autocrlf=true` runs with a complete `../fundamental` source tree
- **THEN** the script exits 0, copied files appear under `vendor/fundamental/arch`, `vendor/fundamental/src`, `vendor/fundamental/include`, and `vendor/fundamental/.opencode/skills`, and no path ending in `\r` is created

#### Scenario: Script runs from a different working directory
- **WHEN** `vendor-fundamental.sh` is invoked through its absolute path while the current directory is outside the repository
- **THEN** it resolves paths from its own location, copies into the repository's `vendor/fundamental/` tree, and exits 0

#### Scenario: Script stops on the first failing command
- **WHEN** any copy command fails while `vendor-fundamental.sh` runs
- **THEN** the script exits with a non-zero status without continuing to later commands or printing a success message

### Requirement: Shell vendor script validates required sources before copying
`vendor-fundamental.sh` SHALL verify that the sibling `../fundamental` source directories `arch`, `src`, `include`, and `.opencode/skills` all exist before copying anything; if any is missing it SHALL print an error naming the missing path and exit non-zero without modifying `vendor/fundamental/`.

#### Scenario: Missing source directory aborts before copying
- **WHEN** `vendor-fundamental.sh` runs and any of `../fundamental/arch`, `../fundamental/src`, `../fundamental/include`, or `../fundamental/.opencode/skills` is absent
- **THEN** the script exits non-zero with an error naming the missing directory, makes no changes to `vendor/fundamental/`, and does not report success

### Requirement: Shell vendor script copies and verifies the source trees
`vendor-fundamental.sh` SHALL copy all four source directories into their `vendor/fundamental/` counterparts and verify every source file exists at the matching destination with identical content (not timestamps). On success it SHALL exit 0 and print a completion message; on copy, enumeration, or verification failure it SHALL report an error identifying the failing tree or path to stderr, exit non-zero, and print no success message.

#### Scenario: Successful vendoring copies all trees
- **WHEN** all required directories exist under `../fundamental` and `vendor-fundamental.sh` runs
- **THEN** every file under `arch`, `src`, `include`, and `.opencode/skills` exists at the corresponding path in `vendor/fundamental/` with identical content, and the script exits 0 with a completion message

#### Scenario: Verification failure is reported
- **WHEN** after copying, a destination file is missing or its content differs from the corresponding source file
- **THEN** verification fails, the script prints an error naming the missing or mismatching destination path to stderr, exits non-zero, and prints no success message

#### Scenario: Enumeration failure aborts verification
- **WHEN** source tree enumeration fails while `vendor-fundamental.sh` verifies the copied trees
- **THEN** the script prints an error naming the failing tree to stderr, exits non-zero, and prints no success message

#### Scenario: Unchanged upstream still verifies
- **WHEN** `vendor-fundamental.sh` runs again with an unchanged `../fundamental` tree
- **THEN** the content-based verification passes and the script exits 0

### Requirement: Vendoring does not delete stale destination files
The vendor scripts SHALL NOT remove stale destination files that exist in `vendor/fundamental/` but not in the source tree and whose paths do not collide with a source entry; they SHALL only create or overwrite files from the source. A path-type collision (a destination file where the source has a directory, or a destination directory where the source has a file) may be replaced or cause the copy to fail.

#### Scenario: Shell script preserves stale destination files
- **WHEN** `vendor/fundamental/` contains a file absent from `../fundamental` and `vendor-fundamental.sh` runs successfully
- **THEN** the stale file remains in place and the script exits 0

#### Scenario: Batch script preserves stale destination files
- **WHEN** `vendor\fundamental\` contains a file absent from `..\fundamental` and `vendor-fundamental.bat` runs successfully
- **THEN** the stale file remains in place and the script exits 0 with a completion message

### Requirement: Windows vendor script validates required sources before copying
The repository root SHALL provide `vendor-fundamental.bat` that runs under cmd.exe, resolves paths from its own location, and checks that `..\fundamental\arch`, `..\fundamental\src`, `..\fundamental\include`, and `..\fundamental\.opencode\skills` exist before copying. If any is missing it SHALL print an error naming the missing path, exit with a non-zero exit code, and leave `vendor\fundamental\` unmodified.

#### Scenario: Missing source directory aborts batch vendoring
- **WHEN** `vendor-fundamental.bat` runs and any required source directory under `..\fundamental` is absent
- **THEN** it exits with a non-zero exit code, prints an error naming the missing directory, leaves `vendor\fundamental\` unchanged, and does not print a success message

### Requirement: Windows vendor script copies and verifies the source trees
`vendor-fundamental.bat` SHALL copy `arch`, `src`, `include`, and `.opencode\skills` into the matching directories under `vendor\fundamental\`, then verify every source file exists at the destination with identical content. On success it SHALL exit 0 and print a completion message; on copy or verification failure it SHALL report an error identifying the failing tree or path to stderr, exit non-zero, and print no success message.

#### Scenario: Script runs from a different working directory
- **WHEN** `vendor-fundamental.bat` is invoked through its absolute path with the current directory outside the repository and all sources present
- **THEN** it resolves the source and destination paths from its own location, copies the trees into the repository's `vendor\fundamental\`, and exits 0

#### Scenario: Successful Windows vendoring copies all trees
- **WHEN** all required directories exist under `..\fundamental` and `vendor-fundamental.bat` runs
- **THEN** every source file is present at the corresponding path in `vendor\fundamental\` with identical content, the script exits 0, and it prints a completion message

#### Scenario: Copy failure in batch script exits non-zero
- **WHEN** copying a tree fails, for example because a destination path cannot be written
- **THEN** `vendor-fundamental.bat` prints an error identifying the failing tree or path to stderr, exits with a non-zero exit code, and does not print a success message

#### Scenario: Verification failure in batch script exits non-zero
- **WHEN** a destination file is missing or its content differs from the corresponding source file after copying
- **THEN** `vendor-fundamental.bat` prints an error naming the missing or mismatching destination path to stderr, exits with a non-zero exit code, and does not print a success message
