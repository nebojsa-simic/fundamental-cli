# file-dependency-copy Specification

## Purpose

Defines the `file://` filesystem-copy transport: verbatim raw paths, recursive copy without links, shared name and path validation, and staged installation into `vendor/<name>` with rollback.

## ADDED Requirements

### Requirement: File source copy without pinning
The installer SHALL accept only `file://<raw path>` filesystem-copy specifications and reject other transports. The raw path after `file://` SHALL be used verbatim without decoding or normalization and MAY be relative, absolute, a Windows drive path, or a UNC path. File sources SHALL NOT add a reference (any `@` is a path byte) and any digest is ignored. Copying SHALL copy regular files and directories byte-for-byte, reject symlinks and reparse points anywhere, and never create links.

#### Scenario: Relative, absolute, drive, and UNC paths copied
- **WHEN** `file://../shared`, `file:///opt/shared`, `file://C:\libs\shared`, or `file://\\server\share\shared` is installed with a readable source directory
- **THEN** the tree is copied byte-for-byte into `vendor/<name>` with its raw path preserved verbatim

#### Scenario: At sign and digest ignored
- **WHEN** `file://../shared@v1` or `file://../shared#sha256=<valid hex>` is installed
- **THEN** `@v1` is used as a literal path byte, the digest is ignored without verification, and the install succeeds

#### Scenario: Source symlink rejected
- **WHEN** the source root, an ancestor component, or any entry in the source tree is a symbolic link or reparse point
- **THEN** install fails with the symlink/reparse error and creates no partial destination or staging tree

#### Scenario: Non-file transport rejected
- **WHEN** a `https://`, `github://`, `ssh://`, `git://`, or `git+file://` specification is passed to the file installer
- **THEN** it fails with the unsupported-transport error and makes no filesystem changes

### Requirement: Name validation rules
Names SHALL be validated before filesystem changes: valid UTF-8, 1 to 255 bytes, one safe path component on both platforms, rejecting `.`/`..`, separators, control bytes, Windows-forbidden characters, trailing dot or space, Windows reserved device names, and `.fun-` names ignoring case.

#### Scenario: Invalid names rejected before changes
- **WHEN** the dependency name is empty, `.`, `..`, `a/b`, contains a control byte, ends with a dot or space, is a Windows reserved name, is 256 bytes, or starts with `.fun-` in any case
- **THEN** install fails with the invalid-name error and makes no filesystem changes

#### Scenario: Valid names accepted including Unicode
- **WHEN** the dependency name is `shared`, `my-lib`, `.hidden`, or a valid 255-byte name
- **THEN** name validation accepts it on both platforms

### Requirement: Source and path validation
Raw and composed paths of 4096 bytes or more or with any component over 255 UTF-8 bytes SHALL fail path-too-long. Missing sources fail source-not-found, regular-file sources fail source-not-directory, and other special non-directory entries such as a FIFO, socket, or device fail source-unsupported-entry. Failures make no filesystem changes.

#### Scenario: Missing or non-directory source rejected
- **WHEN** the source path does not exist, names a regular file, or names a special non-directory entry such as a FIFO, socket, or device
- **THEN** install fails with source-not-found, source-not-directory, or source-unsupported-entry respectively and makes no filesystem changes

#### Scenario: Oversized path or component rejected
- **WHEN** a raw or composed path is 4096 bytes or more, or any path component exceeds 255 UTF-8 bytes
- **THEN** install fails with the path-too-long error before mutation without truncating the path

### Requirement: Staged copy installation and rollback
Installation SHALL copy the source into a staging directory inside `vendor/` and place it at `vendor/<name>` only after the complete copy succeeds, creating `vendor/` if absent. An existing real-directory `vendor/<name>` SHALL be replaced only after staging succeeds, moving the old tree to a recognizable backup and restoring it if the swap fails. Failures SHALL clean staging, never follow links, never create partial destinations, and never touch `fun.ini`.

#### Scenario: Install into a new destination
- **WHEN** `vendor/<name>` does not exist and the source copy succeeds
- **THEN** `vendor/<name>` contains the copied tree and no staging or backup directories remain in `vendor/`

#### Scenario: Replace an existing destination directory
- **WHEN** `vendor/<name>` is an existing real directory and the staged copy succeeds
- **THEN** `vendor/<name>` contains the new tree, files unique to the old tree are gone, and no staging or backup directory remains

#### Scenario: Swap failure restores old destination
- **WHEN** moving staging to `vendor/<name>` fails after the old destination moved to backup
- **THEN** the backup is restored as `vendor/<name>`, staging is removed, and the failure error is returned

#### Scenario: Manifest untouched
- **WHEN** a copy or install succeeds or fails while a `fun.ini` exists
- **THEN** the manifest contents are byte-for-byte unchanged and no manifest is created when absent
