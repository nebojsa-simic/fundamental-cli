# Proposal

## Why

File-based dependencies (`file://<path>`) and reusable tree relocation need a local recursive copy primitive before manifest editing (#3) and dependency commands (#7) can use them. The existing fundamental `Path` type loses Windows drive and UNC roots, and naive directory copies can follow links, leave partial `vendor/<name>` trees, or damage the existing destination and manifest on failure. This change implements the copy slice tracked by issue #6 (part of #1).

## What Changes

- **New**: A CLI-local raw-path package copy module (`src/package/copy.c` / `src/package/copy.h`) exposing:
  - a generic recursive tree-copy helper that copies a validated source directory into a new destination directory and cleans up any partial destination on failure;
  - a `file://` dependency install helper taking a parsed `FunDepSpec` and a validated dependency name, copying through a sibling staging directory inside `vendor/`, then swapping into `vendor/<name>` with rollback on controlled failure.
- **New**: Platform copy backends under `arch/package/windows-amd64/` and `arch/package/linux-amd64/` implementing raw-path handling (relative, absolute, Windows drive `C:\...`/`C:/...`, UNC `\\server\share\...`), entry-kind detection (including symlink/reparse point), directory listing, directory creation, chunked file copy, recursive removal, exclusive rename, and directory identity comparison. Shared code contains no `#ifdef` or runtime platform branching.
- **New**: Strict validation:
  - source must exist and be a real directory;
  - any symlink or reparse point anywhere in the source path or source tree—including source-path ancestor components (`link/sub`, Windows `junc\sub`), the source root (including trailing `/`/`.` forms), and entries at any depth—is rejected on both Windows and Linux with the same error contract via component-wise no-follow source inspection;
  - dependency names must be valid UTF-8 and a single safe path component (1-255 bytes; NUL terminates the name and is not an embedded name byte; reject control bytes 0x01-0x1F and 0x7F, separators, Windows-forbidden characters, trailing dot/space, and reserved device names) under shared cross-platform rules;
  - non-`file://` transports, malformed specifications, and invalid UTF-8/NUL/zero-length paths are rejected;
  - source entries whose names cannot be represented as valid UTF-8 (including Windows unpaired surrogates) are rejected as source-unsupported-entry on both platforms;
  - raw top-level paths of 4096 bytes or more, or with a component over 255 UTF-8 bytes on either platform, fail with an explicit path-too-long error before platform qualification and before any mutation via a platform `validate_path` arch/ops operation (shared code stays platform-branch-free); traversal child paths are checked when composed and failure removes partial destination/staging (never truncation);
  - symlink/reparse source paths are inspected without following trailing separators, `.` components, or ancestor components (so `link`, `link/.`, `link/sub` are rejected on both platforms), and Windows rejects pre-prefixed `\\?\`/`\\?\UNC\`, device-namespace `\\.\` (including separator-normalized `//./` and mixed forms), and Windows-invalid filename syntax as invalid-path while Linux treats those bytes literally; vendor/destination non-directory entries including Linux FIFO/socket are rejected as invalid-destination.
- **New**: Staged installation with complete-copy-before-replace, bounded hash-based recognizable staging/backup names `.fun-stage-<h>-<n>`/`.fun-backup-<h>-<n>` (safe for 255-byte names, 64-candidate bound with I/O failure on exhaustion), cleanup of staging on failure (with installer-owned removal of a newly created empty `vendor/` after copy or swap errors), rollback of a moved destination on controlled swap failure (with a distinct rollback-failed error if rollback also fails), best-effort backup deletion after success only, and Windows pre-prefixed `\\?\` raw input rejection (extended prefix is internal only).
- **New**: Platform-specific path translation (Windows internal qualification to wide extended-length paths, Linux raw syscalls with exclusive `renameat2(RENAME_NOREPLACE)` and no racy fallback) isolated in arch backends; shared validation requires valid UTF-8 for paths and names.
- **New**: Chunked file copying so memory use does not grow with file size; nested and empty directories are preserved; symlinks are never created.
- **New**: No manifest reading or writing; `fun.ini` is untouched on success and failure.
- **New**: Integration tests under `tests/file-dependency-copy/` runnable on Windows and Linux, with platform test helpers for filesystem setup, symlink/junction creation, path inspection, and fault-injected swap/rollback checks; new test build scripts plus updates to both CLI build scripts.
- **Excluded**: Manifest reading/writing (#3), CLI commands (`add`, `install`, `update`, `remove`, `list` — #7), GitHub/git sources (#4/#5), digest verification, documentation (#8), and changes to the stale `fun-package-manager` change or the legacy `fun.ini` (`fundamental = local`).

## Capabilities

### New Capabilities

- `file-dependency-copy`: Raw-path recursive directory copying with symlink/reparse-point rejection, explicit path limits, and staged `file://` dependency installation into `vendor/<name>` with validated names, overlap protection, rollback, and manifest isolation.

### Modified Capabilities

<!-- No existing capability requirements are modified by this change. -->

## Impact

- **Code**: New `src/package/copy.c`, `src/package/copy.h`, and internal arch contract header; new `arch/package/windows-amd64/copy.c` and `arch/package/linux-amd64/copy.c`. Existing `src/package/spec.h` is consumed unchanged.
- **Build**: `build-windows-amd64.bat` and `build-linux-amd64.sh` include the shared module and the matching platform backend. New `tests/file-dependency-copy/build-windows-amd64.bat` and `tests/file-dependency-copy/build-linux-amd64.sh` build the test suite.
- **Tests**: New standalone Windows/Linux integration test suite exercising real filesystem copies, symlink/reparse rejection, name/source/path validation, replacement/rollback, and manifest preservation.
- **Behavior**: New internal library APIs only; no CLI command calls them yet, no manifest format or `fun.ini` behavior changes, and no GitHub issues are modified.
- **Later slices**: #7 wires the installer to manifests and commands; #4/#5 can reuse the generic tree-copy helper for relocating fetched trees.
