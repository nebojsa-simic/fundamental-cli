# Spec Delta

## ADDED Requirements

### Requirement: Read-only tree cleanup on Windows
On Windows, recursive tree removal used by copy, GitHub, and git cleanup SHALL clear the read-only attribute recursively on regular files and directories before deletion, so trees containing read-only entries (such as git loose objects) are removed successfully. Attribute-clear or deletion failures SHALL continue to return I/O under existing cleanup and rollback semantics.

#### Scenario: Read-only nested tree removed
- **WHEN** on Windows recursive removal is requested for a directory containing nested regular files and directories with the read-only attribute set
- **THEN** removal clears the read-only attribute and deletes the entire tree successfully, leaving no entries

#### Scenario: Cleanup of git temporary repository works on Windows
- **WHEN** a real git install on Windows removes its temporary repository containing read-only loose objects inside staging
- **THEN** the temporary repository and staging are fully removed and the installed destination contains no `.git` or temporary files

#### Scenario: Cleanup deletion failure reports I/O
- **WHEN** on Windows recursive removal cannot delete an entry, for example a file held open without delete sharing
- **THEN** recursive removal returns the I/O error without reporting success
