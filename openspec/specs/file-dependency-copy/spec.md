# file-dependency-copy Specification

## Purpose

Defines raw-path recursive directory copying and staged installation of `file://` dependencies into `vendor/<name>` with strict source, name, and path validation, symlink/reparse-point rejection, bounded-memory copying, rollback-safe replacement, and manifest isolation.

## Requirements

### Requirement: Raw path handling
Paths SHALL be valid UTF-8 raw byte slices passed verbatim from shared logic to the platform backend without conversion to fundamental `Path` components, separator rewriting, percent-decoding, or normalization. Invalid UTF-8, zero-length slices, or embedded NUL SHALL fail with invalid-path. Relative and absolute paths resolve against the working directory. Windows supports drive-rooted (`C:\...`, `C:/...`) and UNC paths; Linux treats backslash and drive-like text as ordinary filename bytes.

#### Scenario: Relative source path
- **WHEN** a tree is copied or installed from a relative raw path such as `../shared/lib` or `work/src`
- **THEN** the tree is read from that path resolved relative to the current working directory

#### Scenario: Absolute source path
- **WHEN** a tree is copied or installed from an absolute raw path
- **THEN** the tree is read from that absolute path without reinterpreting its root as relative

#### Scenario: Windows drive-rooted paths
- **WHEN** on Windows a source is addressed as `C:\libs\shared` or `C:/libs/shared`
- **THEN** the drive letter and root are preserved and the tree is read from that drive path

#### Scenario: Windows accessible UNC path
- **WHEN** on Windows a source is addressed as `\\localhost\C$\...` on a host where that loopback share is accessible
- **THEN** the UNC server and share root are preserved and the tree is read through the UNC path

#### Scenario: Windows missing UNC path is not relative
- **WHEN** on Windows a source is addressed as `\\localhost\<missing-share>\dir` while a local relative tree `localhost\<missing-share>\dir` exists in the working directory
- **THEN** the operation fails with the source-not-found error, does not copy the local trap tree, and leaves the destination absent

#### Scenario: Windows pre-prefixed extended or device path rejected
- **WHEN** on Windows a raw source or destination path begins with `\\?\`, `\\?\UNC\`, or the device namespace `\\.\` directly or after separator normalization (for example `\\.\pipe\x`, `//./pipe/x`, or mixed-separator `\/./pipe/x`)
- **THEN** the operation fails with the invalid-path error and makes no filesystem changes

#### Scenario: Windows invalid filename syntax rejected
- **WHEN** on Windows a raw source or destination path contains a component with Windows-forbidden filename characters such as `*`, `?`, `|`, `<`, or `>`
- **THEN** the operation fails with the invalid-path error and makes no filesystem changes, while Linux treats such bytes as ordinary filename bytes

#### Scenario: Linux raw path bytes
- **WHEN** on Linux a source path contains backslashes or drive-like text such as `C:\libs\shared`
- **THEN** those bytes are treated as ordinary filename bytes of a relative path

#### Scenario: Literal path bytes preserved
- **WHEN** a source path contains a literal `%20` name, a literal `@`, duplicate separators, or a `..` parent component
- **THEN** `%20` and `@` are matched as literal filename bytes (no percent decoding), duplicate separators and `..` resolve with normal filesystem semantics, and the existing target tree is copied

#### Scenario: Child paths composed with slash
- **WHEN** traversal composes a child path from a parent raw path ending with `/`, ending with `\` on Windows, or using mixed separators
- **THEN** the shared join rule inserts a single `/` before the entry name (unless the parent already ends with `/`) and the child is read from the correct filesystem entry

#### Scenario: Invalid raw path encoding
- **WHEN** a raw source or destination path contains embedded NUL bytes or malformed UTF-8
- **THEN** the operation fails with the invalid-path error and makes no filesystem changes

#### Scenario: Zero-length path slice rejected
- **WHEN** a non-NULL path slice with length zero is supplied as source or destination
- **THEN** the operation fails with the invalid-path error and makes no filesystem changes

### Requirement: Path length limits
Caller-supplied and installer-composed top-level paths (source, destination, vendor, `vendor/<name>`, staging/backup candidates) SHALL fail with path-too-long before any filesystem mutation, without truncation, when their valid UTF-8 byte length is 4096 or greater (excluding NUL) or any path component exceeds 255 UTF-8 bytes on either platform. The raw cap is checked before platform qualification; Windows may also fail path-too-long if its qualified path exceeds 32767 UTF-16 units.

#### Scenario: Oversized raw path
- **WHEN** a source or destination path of 4096 or more bytes is supplied
- **THEN** the operation fails with the path-too-long error before creating or modifying anything, without truncating the path

#### Scenario: Path at the byte boundary
- **WHEN** a nonexistent absolute raw source path of exactly 4095 bytes with every component at most 255 UTF-8 bytes is supplied on Windows or Linux
- **THEN** the length and component checks pass and the backend reports source-not-found without truncation or filesystem changes

#### Scenario: Component exceeds 255-byte limit
- **WHEN** a raw source or destination path contains a component longer than 255 UTF-8 bytes on Linux or Windows, such as 256 ASCII bytes or 200 `é` characters (400 bytes), even when the total path is shorter than 4096 bytes
- **THEN** the operation fails with the path-too-long error before creating or modifying anything, without truncation

#### Scenario: Non-ASCII component within byte limit
- **WHEN** a nonexistent source path contains a 200-byte component of 100 `é` characters on Linux or Windows
- **THEN** the length and component checks pass and the backend reports source-not-found on both platforms

#### Scenario: Long valid path copied
- **WHEN** a valid source tree has a raw path longer than the legacy Windows `MAX_PATH` (260 bytes) but shorter than 4096 bytes with in-limit components
- **THEN** it copies successfully on both Windows and Linux

#### Scenario: Composed vendor, destination, staging, or backup path too long
- **WHEN** a composed top-level vendor, destination, staging, or backup path would be 4096 or more bytes or would exceed a component name limit
- **THEN** the operation fails with the path-too-long error before creating or moving any directory, leaves existing vendor, destination, staging/backup entries, and manifest unchanged, and creates no directory to clean up

### Requirement: Traversal child path limits
Source and destination child paths composed during traversal SHALL be length/component-checked when composed, after the destination root and earlier entries may already exist. A composed child path of 4096 or more UTF-8 bytes, or a child component exceeding 255 UTF-8 bytes, SHALL fail with the path-too-long error and cleanup SHALL remove the partial destination or staging tree. Child path checks do not occur before destination creation because entry names are known only while walking the source.

#### Scenario: Composed source or destination child path too long
- **WHEN** copying a source tree composes a source or destination child path of 4096 or more bytes
- **THEN** the operation fails with the path-too-long error and removes any partially created destination or staging directory while leaving the source unchanged

#### Scenario: Traversal child component exceeds byte limit
- **WHEN** a source entry name makes a composed child component exceed 255 UTF-8 bytes, such as a Windows entry named with 150 `é` characters (300 bytes) or an injected child-path validation failure on Linux where filesystem entry names are limited to 255 bytes
- **THEN** the operation fails with the path-too-long error and removes any partially created destination or staging directory while leaving the source unchanged

### Requirement: Source validation
The source SHALL exist and be a real directory, not a regular file, symlink, reparse point, or other non-directory entry. Source-root validation failures SHALL produce distinct errors and SHALL NOT create, modify, or remove the destination, staging directories, backup directories, `vendor/`, or any manifest.

#### Scenario: Missing source
- **WHEN** the source path does not exist
- **THEN** the operation fails with the source-not-found error and makes no filesystem changes

#### Scenario: Source path under a regular file
- **WHEN** the source path is `existing-file/child` where `existing-file` is a regular file
- **THEN** the operation fails with the source-not-found error on both Windows and Linux and makes no filesystem changes

#### Scenario: Root-only or dot source path resolves to directory
- **WHEN** the source raw path is `.`, `..`, `/`, Windows drive root `C:\`, or UNC share root `\\server\share` and resolves to an existing directory
- **THEN** source validation recognizes it as a directory (does not report source-not-found from having no named final component), so copying proceeds and installing from `.` reaches overlap validation when the destination lies inside the source

#### Scenario: Source is a regular file
- **WHEN** the source path names a regular file
- **THEN** the operation fails with the source-not-directory error and makes no filesystem changes

#### Scenario: Source is an unsupported special entry on Linux
- **WHEN** on Linux/POSIX the source path names a FIFO, socket, device, or other non-regular, non-directory entry
- **THEN** the operation fails with an unsupported-entry error and makes no filesystem changes

### Requirement: Source entry name encoding
Traversal SHALL require every source entry name to be representable as valid UTF-8. An entry whose name is not valid UTF-8 on Linux, or whose Windows wide name contains unpaired surrogates that cannot convert to valid UTF-8, SHALL fail with the source-unsupported-entry error on both platforms. Such entries SHALL NOT be skipped, lossily converted, replaced, or copied; failure SHALL leave no partial destination or staging tree.

#### Scenario: Linux source entry name is not UTF-8
- **WHEN** a Linux source directory contains an entry whose name bytes are invalid UTF-8 such as a single `0xFF` byte
- **THEN** copying fails with the source-unsupported-entry error, leaves the source unchanged, and removes any partial destination or staging tree

#### Scenario: Windows source entry name has unpaired surrogate
- **WHEN** a Windows source directory contains an entry whose wide name includes an unpaired surrogate such as `U+D800` that cannot convert to UTF-8
- **THEN** copying fails with the source-unsupported-entry error, leaves the source unchanged, and removes any partial destination or staging tree

### Requirement: Symlink and reparse point rejection
Any symlink or reparse point anywhere in the source path or source tree—including ancestor components of the source path, the source root, and entries at any depth—SHALL be rejected with the same symlink/reparse error category on Windows and Linux. Copying SHALL NOT follow source links, materialize linked content, or create symlinks, junctions, or other reparse points in the destination.

#### Scenario: Source root is a symlink or reparse point
- **WHEN** the source root is a symbolic link on Linux or Windows, or a Windows junction/reparse point
- **THEN** the operation fails with the symlink/reparse error and creates no destination content

#### Scenario: Source path traverses symlink or reparse ancestor
- **WHEN** a source path includes a symlink/reparse component before its final component, such as `link/sub`, `link/../target`, Windows `junc\sub`, or drive/UNC/relative variants with such an ancestor
- **THEN** the operation fails with the symlink/reparse error, does not copy the linked target content, and leaves no destination or staging tree

#### Scenario: Source root symlink with trailing separator or dot
- **WHEN** a symlink or reparse point source root is supplied as `link`, `link/`, `link//`, `link/.`, or `link/./` (and on Windows also `link\`, `link\.`, or mixed-separator forms)
- **THEN** the backend trims trailing separators and `.` components for no-follow inspection, fails with the symlink/reparse error, and does not copy the link target

#### Scenario: Nested file symlink
- **WHEN** a source tree contains a symbolic link to a regular file at any depth
- **THEN** the operation fails with the symlink/reparse error and leaves no copied destination or staging tree

#### Scenario: Nested directory symlink or junction
- **WHEN** a source tree contains a symbolic link to a directory or a Windows directory junction at any depth
- **THEN** the operation fails with the symlink/reparse error and does not descend into the linked target

#### Scenario: Destination never contains links
- **WHEN** a normal source tree is copied successfully
- **THEN** every destination entry is a real directory or regular file and no symlink or reparse point is created

### Requirement: Bounded chunked copy
Regular files SHALL be copied byte-for-byte in bounded chunks so memory use does not grow with file size. Directory trees SHALL preserve nested directories, empty directories, entry names, and binary file contents. Preserving timestamps, permissions, ACLs, or other metadata is not required.

#### Scenario: Large file copied completely
- **WHEN** a source tree contains a file larger than the fixed copy chunk size
- **THEN** the destination file has identical size and byte content

#### Scenario: Nested and empty directories preserved
- **WHEN** a source tree contains nested directories, empty directories, and files at multiple depths
- **THEN** the destination contains the same directory structure including all empty directories and files

#### Scenario: Binary content preserved
- **WHEN** files contain arbitrary binary bytes including NUL bytes and non-UTF-8 data
- **THEN** the copied files match the source bytes exactly

### Requirement: Generic tree copy
A reusable copy-tree operation SHALL copy a validated source directory to a destination path that does not already exist, creating the destination and nested entries. It SHALL reject an existing destination unchanged, reject a destination inside the source tree with an overlap error, and remove any partially created destination on failure. If cleanup removal itself fails, it SHALL return the I/O error instead of success or the original error.

#### Scenario: Copy tree to a new destination
- **WHEN** a valid source directory is copied to a destination path that does not exist
- **THEN** the destination is created and mirrors the source tree

#### Scenario: Destination already exists
- **WHEN** the destination path already exists
- **THEN** the operation fails with the destination-exists error and leaves the existing destination unchanged

#### Scenario: Failure cleans up partial destination
- **WHEN** copying fails partway through, for example after encountering a nested symlink
- **THEN** the operation returns an error and removes the partially created destination tree

#### Scenario: Failure cleanup removal fails
- **WHEN** copying fails partway and removal of the partially created destination also fails
- **THEN** the operation returns the I/O error and never returns success

#### Scenario: Destination inside source tree
- **WHEN** the destination path is a descendant of the source directory
- **THEN** the operation fails with the overlap error, removes the created destination directory, and leaves the source tree unchanged

### Requirement: Dependency name validation
Names SHALL be validated before any filesystem change. Names SHALL be valid UTF-8, 1 to 255 bytes and one safe path component on both platforms: reject `.`, `..`, separators, embedded control bytes 0x01-0x1F, 0x7F, Windows-forbidden `<>:"|?*`, trailing dot or space, and Windows reserved device names; `.fun-` names ignoring ASCII case are reserved and rejected. Invalid UTF-8 SHALL fail with the invalid-name error on both platforms; valid names are stored verbatim without decoding or case folding.

#### Scenario: Empty or dot names rejected
- **WHEN** the dependency name is empty, `.`, or `..`
- **THEN** the operation fails with the invalid-name error and makes no filesystem changes

#### Scenario: Separators and drive colon rejected
- **WHEN** the dependency name is `a/b`, `a\b`, `a:b`, or `C:foo`
- **THEN** the operation fails with the invalid-name error and creates nothing

#### Scenario: Forbidden characters and control bytes rejected
- **WHEN** the dependency name contains any of `<`, `>`, `:`, `"`, `|`, `?`, `*`, any byte 0x01-0x1F, or 0x7F
- **THEN** the operation fails with the invalid-name error

#### Scenario: Trailing dot or space rejected
- **WHEN** the dependency name ends with `.` or a space
- **THEN** the operation fails with the invalid-name error

#### Scenario: Windows reserved device names rejected
- **WHEN** the dependency name or its portion before the first dot is a case-insensitive Windows reserved name such as `CON`, `con.txt`, `PRN`, `AUX`, `NUL`, `COM1`, `LPT9.log`, `CONIN$`, or `CONOUT$`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux

#### Scenario: Valid names accepted including Unicode
- **WHEN** the dependency name is `shared`, `my-lib`, `.hidden`, `name.with.dots`, `café`, `日本語`, or a valid 255-byte name
- **THEN** name validation accepts it on both platforms

#### Scenario: Invalid UTF-8 name rejected on both platforms
- **WHEN** the dependency name contains malformed UTF-8 such as `0xC0 0xAF`, a lone `0x80`, or truncated `0xE2 0x82`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux

#### Scenario: Overlong name rejected
- **WHEN** the dependency name is 256 bytes or longer
- **THEN** the operation fails with the invalid-name error

#### Scenario: Reserved .fun- prefix rejected
- **WHEN** the dependency name starts with `.fun-` in any ASCII letter case, such as `.fun-lib`, `.fun-stage-x`, or `.Fun-test`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux and makes no filesystem changes, while `.hidden` remains valid

### Requirement: File dependency specification handling
The installer SHALL accept a parsed `FunDepSpec` and NUL-terminated name. It SHALL accept only file transport/scheme, derive the raw path by removing exactly the leading `file://` from the full source slice without decoding or normalization, ignore any digest without verification, and do no network/git/archive work. NULL direct pointers SHALL fail with null-argument, malformed spec fields with invalid-specification, and invalid raw paths with invalid-path.

#### Scenario: File transport installed from raw path
- **WHEN** a `file://../shared` or `file:///opt/shared` specification and a valid name are passed to the installer
- **THEN** the raw path after `file://` is used and the tree is installed at `vendor/<name>`

#### Scenario: Windows raw paths from file specifications
- **WHEN** a `file://C:\libs\shared`, `file://C:/libs/shared`, or `file://\\server\share\shared` specification is installed on Windows
- **THEN** the drive or UNC raw path is preserved and used as the source

#### Scenario: Verbatim path and ignored digest
- **WHEN** parsed specifications `file://../shared%20lib` and `file://../shared@v1#sha256=0000000000000000000000000000000000000000000000000000000000000000` are installed
- **THEN** `%20` and `@v1` are used as literal directory-name bytes, the digest is ignored without verification, and the copies succeed

#### Scenario: Non-file transport rejected
- **WHEN** a `https://`, `github://`, `ssh://`, `git://`, or `git+file://` specification is passed to the file installer
- **THEN** the operation fails with the unsupported-transport error and does not create or modify `vendor/`, destination, or manifest

#### Scenario: Null direct arguments rejected
- **WHEN** the `spec` argument or the `name` argument is NULL
- **THEN** the operation fails with the null-argument error and makes no filesystem changes

#### Scenario: Malformed specification fields rejected
- **WHEN** `spec->source` is NULL, `source_length` is less than 7, the `file://` prefix is missing, or the raw path is empty
- **THEN** the operation fails with the invalid-specification error and makes no filesystem changes

#### Scenario: Invalid raw path from specification rejected
- **WHEN** the raw path slice after `file://` contains embedded NUL bytes or invalid UTF-8
- **THEN** the operation fails with the invalid-path error and makes no filesystem changes

### Requirement: Staged installation and replacement
The installer SHALL copy the source into a staging directory directly in `vendor/` and place it at `vendor/<name>` only after the complete copy succeeds, creating `vendor/` if absent. An absent destination SHALL be created by renaming staging. An existing real-directory destination SHALL be replaced only after staging succeeds: move old destination to a recognizable backup, move staging into place, delete backup.

#### Scenario: Install into a new destination
- **WHEN** `vendor/<name>` does not exist and the source copy succeeds
- **THEN** `vendor/<name>` contains the copied tree and no staging or backup directories remain in `vendor/`

#### Scenario: Replace an existing destination directory
- **WHEN** `vendor/<name>` is an existing real directory and the staged copy succeeds
- **THEN** `vendor/<name>` contains the new tree, files unique to the old tree are gone, and no staging or backup directory remains

#### Scenario: Vendor directory created when absent
- **WHEN** `vendor/` does not exist and a valid install runs
- **THEN** the installer creates `vendor/` and installs the tree at `vendor/<name>`

### Requirement: Staging and backup naming
The installer SHALL name staging and backup entries inside `vendor/` as `.fun-stage-<h>-<n>` and `.fun-backup-<h>-<n>`, where `<h>` is 16 lowercase hex digits of the 64-bit FNV-1a hash of the dependency name's UTF-8 bytes and `<n>` is a decimal index `0..63`. Leaf names SHALL NOT embed the dependency name, SHALL skip existing entries without overwriting them, and SHALL fail with I/O when all 64 candidates exist.

#### Scenario: Maximum-length dependency name installs and replaces
- **WHEN** a valid 255-byte dependency name is installed into a new destination and then replaced over an existing destination
- **THEN** both operations succeed with `.fun-stage-<h>-<n>`/`.fun-backup-<h>-<n>` leaf names shorter than 255 bytes and no staging or backup entries remain

#### Scenario: Stale recognizable staging or backup directories
- **WHEN** `vendor/` already contains unrelated `.fun-stage-<h>-<n>` or `.fun-backup-<h>-<n>` entries, including candidate names for the same install
- **THEN** they are not treated as an installed destination, are not overwritten, and the install uses non-colliding candidates

#### Scenario: Staging candidate exhaustion
- **WHEN** all 64 staging candidates `.fun-stage-<h>-0` through `.fun-stage-<h>-63` already exist in `vendor/`
- **THEN** the install fails with the I/O error, creates no staging or destination content, leaves the existing candidates and manifest unchanged, and does not mistakenly use a backup

#### Scenario: Backup candidate exhaustion
- **WHEN** an existing destination is to be replaced and all 64 backup candidates `.fun-backup-<h>-0` through `.fun-backup-<h>-63` already exist in `vendor/`
- **THEN** the install fails with the I/O error, removes its staging directory, leaves the existing destination, candidates, and manifest unchanged

### Requirement: Failure rollback and cleanup
On copy or controlled rename failure, the installer SHALL keep an existing destination unchanged, keep an absent destination absent, and remove staging. If moving staging fails after the old destination moved to backup, it SHALL rename the backup back and report failure; if rollback fails, it SHALL return rollback-failed with the old tree at its backup path and manifest untouched. Backup deletion after success SHALL be best-effort and never undo or fail the install.

#### Scenario: Copy failure with existing destination
- **WHEN** staging fails after encountering a nested symlink/reparse point or I/O error while `vendor/<name>` already exists
- **THEN** the old `vendor/<name>` tree is intact, the staging directory is removed, and the failure is reported

#### Scenario: Copy failure with absent destination
- **WHEN** staging fails while `vendor/<name>` does not exist and `vendor/` pre-existed
- **THEN** `vendor/<name>` remains absent, the staging directory is removed, and the failure is reported

#### Scenario: Copy failure removes newly created vendor
- **WHEN** staging fails in a project where `vendor/` did not exist and the installer created it
- **THEN** `vendor/<name>` remains absent, staging is removed, and the newly created empty `vendor/` directory is removed

#### Scenario: Swap failure removes newly created vendor
- **WHEN** swapping staging to an absent `vendor/<name>` fails in a project where `vendor/` did not exist and the installer created it
- **THEN** the installer removes staging, removes the newly created empty `vendor/`, keeps `vendor/<name>` absent, and returns the error

#### Scenario: Controlled swap failure rolls back
- **WHEN** moving staging to `vendor/<name>` fails after the old destination was renamed to backup
- **THEN** the backup is renamed back to `vendor/<name>`, the old tree is intact, staging is removed, and the I/O error is returned

#### Scenario: Rollback failure leaves recognizable backup
- **WHEN** moving staging to `vendor/<name>` fails and the subsequent rollback rename of backup to destination also fails
- **THEN** the operation returns the rollback-failed error, the old tree remains at its recognizable `.fun-backup-<h>-<n>` path, staging cleanup is attempted, and the manifest is unchanged

#### Scenario: Backup deletion failure after successful swap
- **WHEN** the new destination is installed successfully but deletion of the old `.fun-backup-<h>-<n>` backup directory fails
- **THEN** the installation reports success with the new destination present and the leftover backup remains recognizable under its `.fun-backup-<h>-<n>` name

### Requirement: Destination and overlap validation
The installer SHALL validate vendor and existing destination before staging, rejecting a vendor or destination that is a file, symlink, reparse point, or other non-directory entry (such as a Linux FIFO, socket, or device) with invalid-destination and no changes. It SHALL reject source trees containing the staging or destination location with overlap error; overlap is detected during staged copy, which cleans staging if created, and leaves destination, vendor contents, and manifest unchanged.

#### Scenario: Destination not a real directory
- **WHEN** `vendor/<name>` is a regular file, symlink, reparse point, or other non-directory entry such as a Linux FIFO
- **THEN** the installer fails with the invalid-destination error, leaves that entry and any symlink target untouched, and no staging directory remains

#### Scenario: Vendor path not a real directory
- **WHEN** `vendor` exists as a regular file, symlink, reparse point, or other non-directory entry such as a Linux FIFO
- **THEN** the installer fails with the invalid-destination error, leaves `vendor` untouched, and creates no staging or destination

#### Scenario: Source contains staging or destination rejected
- **WHEN** the source tree contains the staging or destination location, such as installing from the project root or `vendor` itself
- **THEN** the installer fails with the overlap error, cleans staging if it was created, preserves any existing destination, and leaves no partial destination or manifest change

### Requirement: Manifest untouched
The copy module and installer SHALL NOT read, create, modify, or delete `fun.ini` or any dependency manifest, and SHALL NOT require a manifest to exist. Copy or install success and failure SHALL leave any existing manifest byte-for-byte unchanged and SHALL NOT create a manifest when absent.

#### Scenario: Failure preserves existing manifest
- **WHEN** a copy or install fails while a `fun.ini` file exists in the working directory
- **THEN** the manifest contents are byte-for-byte unchanged

#### Scenario: Failure with no manifest
- **WHEN** a copy or install fails in a directory without `fun.ini`
- **THEN** no manifest file is created

#### Scenario: Success preserves existing manifest
- **WHEN** an install succeeds while a `fun.ini` file exists
- **THEN** the manifest contents are byte-for-byte unchanged

#### Scenario: Success without manifest
- **WHEN** a copy or install succeeds in a directory without `fun.ini`
- **THEN** the operation succeeds and no manifest file is created

### Requirement: Platform parity
Windows and Linux SHALL exhibit identical observable behavior and error categories for equivalent valid UTF-8 inputs valid on both platforms, including missing/non-directory sources, symlink/reparse rejection, name/path validation, source entry encoding, overlap, staged replacement, and rollback. Shared logic SHALL have no compile-time or run-time platform branching.

#### Scenario: Source entry name error parity
- **WHEN** a source tree on Linux contains an entry name of invalid UTF-8 bytes and a source tree on Windows contains a wide entry name with an unpaired surrogate
- **THEN** both platforms return the source-unsupported-entry error and leave no partial destination or staging tree

#### Scenario: Symlink error parity
- **WHEN** a source root is a symlink/reparse point on Windows and on Linux
- **THEN** both platforms return the same symlink/reparse error category

#### Scenario: Name and path validation parity
- **WHEN** invalid dependency names (including invalid UTF-8) or oversized raw paths are supplied on Windows and on Linux
- **THEN** both platforms return the same corresponding error categories without filesystem changes

#### Scenario: Component limit parity
- **WHEN** a path with a 200-`é` (400-byte) component is supplied on Windows and on Linux
- **THEN** both platforms return the path-too-long error without filesystem changes

#### Scenario: Swap and rollback parity
- **WHEN** an existing destination is replaced on Windows and on Linux
- **THEN** both platforms replace only after staging succeeds and restore the old destination on controlled swap failure

### Requirement: Error reporting
The module SHALL provide stable, non-empty, pairwise-distinct messages for every result code including success. Each failure category SHALL have a distinct code covering null argument, invalid path/name/spec, unsupported transport, source missing/not-directory/symlink/reparse/unsupported entry, overlap, path too long, destination exists/invalid, I/O, out of memory, and rollback failure.

#### Scenario: Message for every result code
- **WHEN** messages are requested for every result code including success
- **THEN** each message is non-empty and all messages are pairwise distinct

#### Scenario: Null pointer arguments produce distinct code
- **WHEN** a direct pointer argument such as `source`, `destination`, `spec`, or `name` is NULL
- **THEN** the null-argument error code is returned without filesystem access

### Requirement: Failure result semantics
An operation that has already failed SHALL NOT return success, including when cleanup removal of its partial destination or staging also fails; such cleanup failure SHALL return I/O (except a failed rollback SHALL still return rollback-failed after best-effort staging cleanup). Best-effort deletion of a backup after a successful replacement is excluded: its failure SHALL NOT change the successful result and leaves the recognizable backup in place.

#### Scenario: Failure never reports success
- **WHEN** validation, copy, rename, or rollback fails, or cleanup removal after such an already-failed operation also fails
- **THEN** the returned code is an error code and never the success code

#### Scenario: Staging cleanup failure overrides swap error
- **WHEN** a swap rename fails and the swap operation's subsequent staging removal also fails
- **THEN** the operation returns the I/O error, never the success code and never the original non-I/O error

#### Scenario: Failed rollback preserves rollback error
- **WHEN** rollback rename fails and the best-effort staging cleanup after that failed rollback also fails
- **THEN** the operation still returns the rollback-failed error, the backup remains recognizable, and never returns success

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
