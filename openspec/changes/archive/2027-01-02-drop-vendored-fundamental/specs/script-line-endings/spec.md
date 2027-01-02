# Spec Delta

## MODIFIED Requirements

### Requirement: Shell scripts use LF line endings
The repository SHALL define `*.sh text eol=lf` in a root `.gitattributes` so tracked shell scripts are stored and checked out with LF line endings regardless of `core.autocrlf`, and tracked shell scripts SHALL be renormalized to this policy.

#### Scenario: Fresh Windows clone checks out shell scripts with LF
- **WHEN** the repository is freshly cloned on Windows with `core.autocrlf=true`
- **THEN** `bootstrap-fun.sh` and every other tracked `.sh` file in the worktree contain LF-only line endings

#### Scenario: Renormalization records the policy in the index
- **WHEN** tracked files are renormalized after adding `.gitattributes` and the change is committed
- **THEN** `git ls-files --eol` reports `i/lf` with the `text eol=lf` attribute for every tracked `.sh` file, while a worktree `.sh` file not yet refreshed may still report `w/crlf`

#### Scenario: Refreshing the worktree restores LF checkouts
- **WHEN** existing worktree `.sh` files are refreshed after adding `.gitattributes` by removing their stale worktree copies and restoring them from the index with `git checkout -- '*.sh'`
- **THEN** `git ls-files --eol` reports `w/lf` with the `text eol=lf` attribute for every tracked `.sh` file and no `.sh` file is reported as modified by `git status`

#### Scenario: Shell script content with CRLF is normalized on add and checkout
- **WHEN** a `.sh` file containing CRLF line endings is added while the policy is in place, committed, and checked out again
- **THEN** the index stores normalized LF content and the fresh checkout writes the file with LF line endings
