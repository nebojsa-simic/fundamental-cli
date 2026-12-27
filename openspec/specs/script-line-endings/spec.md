# script-line-endings Specification

## Purpose

Defines the repository-level line-ending and file-mode policy for tracked shell and batch scripts so scripts behave correctly when checked out on Windows, Linux, or WSL.

## Requirements

### Requirement: Shell scripts use LF line endings
The repository SHALL define `*.sh text eol=lf` in a root `.gitattributes` so tracked shell scripts are stored and checked out with LF line endings regardless of `core.autocrlf`, and tracked shell scripts SHALL be renormalized to this policy.

#### Scenario: Fresh Windows clone checks out shell scripts with LF
- **WHEN** the repository is freshly cloned on Windows with `core.autocrlf=true`
- **THEN** `vendor-fundamental.sh` and every other tracked `.sh` file in the worktree contain LF-only line endings

#### Scenario: Renormalization records the policy in the index
- **WHEN** tracked files are renormalized after adding `.gitattributes` and the change is committed
- **THEN** `git ls-files --eol` reports `i/lf` with the `text eol=lf` attribute for every tracked `.sh` file, while a worktree `.sh` file not yet refreshed may still report `w/crlf`

#### Scenario: Refreshing the worktree restores LF checkouts
- **WHEN** existing worktree `.sh` files are refreshed after adding `.gitattributes` by removing their stale worktree copies and restoring them from the index with `git checkout -- '*.sh'`
- **THEN** `git ls-files --eol` reports `w/lf` with the `text eol=lf` attribute for every tracked `.sh` file and no `.sh` file is reported as modified by `git status`

#### Scenario: Shell script content with CRLF is normalized on add and checkout
- **WHEN** a `.sh` file containing CRLF line endings is added while the policy is in place, committed, and checked out again
- **THEN** the index stores normalized LF content and the fresh checkout writes the file with LF line endings

### Requirement: Batch scripts use CRLF line endings
The repository SHALL define `*.bat text eol=crlf` in a root `.gitattributes` so tracked batch scripts are stored with normalized LF content in the index and checked out with CRLF line endings in the worktree, and tracked batch scripts SHALL be renormalized to this policy.

#### Scenario: Batch scripts check out with CRLF on Windows
- **WHEN** the repository is freshly cloned on Windows with `core.autocrlf=true`
- **THEN** every tracked `.bat` file in the worktree has CRLF line endings

#### Scenario: Batch scripts check out with CRLF on Linux
- **WHEN** the repository is freshly cloned on Linux
- **THEN** every tracked `.bat` file in the worktree has CRLF line endings

#### Scenario: Fresh checkout reports no spurious script diffs
- **WHEN** `git status --porcelain` runs after a fresh checkout with the policy in place
- **THEN** the working tree is clean and no `.sh` or `.bat` file is reported as modified

#### Scenario: Renormalization covers batch scripts
- **WHEN** tracked files are renormalized after adding `.gitattributes` and the change is committed
- **THEN** `git ls-files --eol` reports LF index content (`i/lf`) with the `text eol=crlf` attribute for every tracked `.bat` file

#### Scenario: Refreshing the worktree restores CRLF batch checkouts
- **WHEN** existing worktree `.bat` files are refreshed after adding `.gitattributes` by removing their stale worktree copies and restoring them from the index with `git checkout -- '*.bat'`
- **THEN** `git ls-files --eol` reports `w/crlf` with the `text eol=crlf` attribute for every tracked `.bat` file and no `.bat` file is reported as modified by `git status`

#### Scenario: Batch script content with CRLF is normalized on add and checkout
- **WHEN** a `.bat` file containing CRLF line endings is added while the policy is in place, committed, and checked out again
- **THEN** the index stores normalized LF content and the fresh checkout writes the file with CRLF line endings

### Requirement: Tracked shell scripts are executable
Every tracked shell script SHALL be recorded in Git with executable mode `100755`, including `tests/tokenizer/build-linux-amd64.sh`, so a fresh Linux checkout can run it directly.

#### Scenario: Missing executable bit is restored
- **WHEN** the repository is inspected after this change with `git ls-files -s -- '*.sh'`
- **THEN** every entry has mode `100755`, including `tests/tokenizer/build-linux-amd64.sh`

#### Scenario: Executable bit is present in a fresh Linux checkout
- **WHEN** the repository is freshly cloned on Linux
- **THEN** each tracked `.sh` file, including `tests/tokenizer/build-linux-amd64.sh`, is executable so `test -x` succeeds
