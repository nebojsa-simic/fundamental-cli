# linux-filesystem Specification

## Purpose

Provides the Linux x86_64 platform support for filesystem operations in this repository's vendored fundamental tree that must work in freestanding builds without a C runtime.

## Requirements

### Requirement: Linux platform creates files via raw system calls
The installed fundamental dependency's Linux x86_64 platform support SHALL provide `fun_platform_file_create` for `linux-amd64` using raw kernel syscalls, creating a new file with requested mode `0644` (subject to the process umask) or truncating an existing file, and returning 0 on success or a negative value on failure (including a NULL path or a failed `close` syscall).

#### Scenario: Create a new file
- **WHEN** `fun_filesystem_create_file` is called on Linux with a valid path whose parent directory exists and the file does not exist
- **THEN** a zero-length file is created at that path and the operation reports success

#### Scenario: Created file permissions
- **WHEN** `fun_filesystem_create_file` creates a new file on Linux under the default umask 022
- **THEN** `stat` reports file mode 0644 (owner read/write, group and other read)

#### Scenario: Truncate an existing file
- **WHEN** `fun_filesystem_create_file` is called on Linux for an existing non-empty file
- **THEN** the file contents are truncated to zero length, the existing file mode is preserved, and the operation reports success

#### Scenario: Creation failure
- **WHEN** `fun_filesystem_create_file` is called on Linux with a path whose parent directory does not exist
- **THEN** the platform implementation returns a negative value and `fun_filesystem_create_file` returns an error

#### Scenario: NULL path rejected
- **WHEN** `fun_platform_file_create` is called on Linux with a NULL path
- **THEN** it returns a negative value (-1) and no file is created

#### Scenario: Close failure reported
- **WHEN** `open` succeeds but the `close` syscall returns a negative value
- **THEN** `fun_platform_file_create` returns a negative value (-1) and does not report success

#### Scenario: Freestanding link without libc
- **WHEN** a Linux project is compiled with `-nostdlib -ffreestanding` and links code that calls `fun_filesystem_create_file`, such as archive extraction
- **THEN** the link succeeds without unresolved libc `open` or `close` symbols and the resulting binary can create files
