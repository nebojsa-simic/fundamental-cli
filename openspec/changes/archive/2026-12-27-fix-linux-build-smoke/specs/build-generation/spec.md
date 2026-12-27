## ADDED Requirements

### Requirement: Generated Linux build scripts compile as freestanding
The generated `build-linux-amd64.sh` SHALL pass `-ffreestanding` to the GCC command that compiles and links the project, alongside `-nostdlib`.

#### Scenario: Linux script includes freestanding flag
- **WHEN** `fun build` generates `build-linux-amd64.sh` on Linux
- **THEN** the main GCC compile/link command includes both `-nostdlib` and `-ffreestanding`

#### Scenario: Generated Linux project uses freestanding startup
- **WHEN** the generated `build-linux-amd64.sh` compiles the vendored Linux startup unit
- **THEN** the startup unit is compiled with `-ffreestanding` so the freestanding startup path is selected and the binary links without libc

### Requirement: Generated Linux build scripts stop on first failure
The generated `build-linux-amd64.sh` SHALL enable `set -e` before running any build command so a failing compile, link, or strip step exits non-zero and the completion message is not printed.

#### Scenario: Generated script enables fail-fast mode
- **WHEN** `build-linux-amd64.sh` is generated for Linux
- **THEN** the script contains `set -e` before its first GCC command

#### Scenario: Generated Linux script fails on compile or link error
- **WHEN** the generated Linux build script encounters a compiler or linker error
- **THEN** the script exits with a non-zero status and does not print `Build complete`

#### Scenario: Generated Linux script fails on strip error
- **WHEN** `strip` fails while running the generated Linux build script after a successful link
- **THEN** the script exits with a non-zero status and does not print `Build complete`

#### Scenario: Generated Linux script succeeds
- **WHEN** all commands in the generated Linux build script succeed
- **THEN** the script exits 0 and prints the completion message after strip

### Requirement: Generated scripts deny command interpretation of names and paths
The generator SHALL deny shell/batch interpretation of the `fun.ini` project `name` and all scanned source/object paths for both Linux and Windows generated scripts by rejecting unsafe values with an explicit generation error before writing a script.

#### Scenario: Project name contains shell injection payload
- **WHEN** `fun.ini` has `name = $(touch /tmp/pwned)x` and `fun build` runs on Linux
- **THEN** generation fails with a non-zero exit and explanatory error, no injected file is created, and no script containing an unescaped payload is written

#### Scenario: Source filename contains shell injection payload
- **WHEN** a project contains a source file named `$(touch pwned2).c` and `fun build` runs
- **THEN** generation fails with a non-zero exit and explanatory error, no injected file is created, and no script is written

#### Scenario: Windows batch script rejects unsafe values
- **WHEN** generating a Windows batch build script whose project name or scanned path contains batch/shell metacharacters
- **THEN** generation fails with an explicit error and no unsafe or partial batch script is written

#### Scenario: Normal project names and paths still work
- **WHEN** `fun.ini` has a normal name such as `my-project` and scanned paths contain only normal relative path characters
- **THEN** the build script is generated normally and `fun build` succeeds

### Requirement: Over-long project names fail deterministically
The generator SHALL check the project-name copy result and zero-initialize its name buffers; a `fun.ini` `name` that does not fit the 64-byte generator buffer SHALL fail with an explicit "Project name too long" generation error before validation or script writing, never fall back to `app`, and never read or display uninitialized bytes.

#### Scenario: Over-long name is rejected on Linux and Windows
- **WHEN** `fun.ini` has a 100-character allowlisted `name` (64 bytes or more) and `fun build` runs
- **THEN** generation exits non-zero with a deterministic "Project name too long" error, displays no uninitialized stack bytes, does not fall back to `app`, and writes no script

#### Scenario: Name at buffer limit still works
- **WHEN** `fun.ini` has a 63-byte allowlisted project name
- **THEN** the name fits the buffer, validation proceeds, and the build script is generated normally

### Requirement: Validation errors sanitize rejected values
Generation error messages SHALL identify the rejected field and SHALL escape or replace non-printable/control bytes (including ESC/ANSI, CR, LF, and other bytes outside printable ASCII) in any rejected project name or path shown, while normal printable values remain readable.

#### Scenario: ANSI escape in project name is sanitized
- **WHEN** `fun.ini` has `name` containing raw ESC/ANSI sequences such as `ESC[31mRED ESC[0m` and `fun build` runs
- **THEN** generation exits non-zero, the error identifies the project name, and output contains no raw ESC/control bytes (escaped representation instead)

#### Scenario: Control byte in source path is sanitized
- **WHEN** a scanned source filename contains a control byte (for example carriage return or bell) and `fun build` runs
- **THEN** the generation error identifies the source path without emitting raw control bytes

#### Scenario: Printable rejected value remains readable
- **WHEN** `fun.ini` has `name = $(touch /tmp/pwned)x`
- **THEN** the generation error identifies the project name and shows the rejected printable characters readably (no raw control bytes)

### Requirement: Generated script construction is bounded and fails explicitly on overflow
The generator SHALL capacity-check every script append and source-list serialization; if content exceeds available buffer space, generation SHALL return an explicit error, `fun build` SHALL exit non-zero, and no truncated or out-of-bounds script SHALL be written.

#### Scenario: Bounded append detects overflow
- **WHEN** an append would exceed the remaining script buffer capacity
- **THEN** the append fails cleanly without advancing beyond the buffer or writing out of bounds

#### Scenario: Oversized Linux source list fails without truncated script
- **WHEN** a scratch Linux project has enough long-named source files in nested directories to exceed source-list/script capacity (for example 152 long-named `.c` files)
- **THEN** `fun build` exits non-zero with an explanatory error and does not write a truncated `build-linux-amd64.sh`

#### Scenario: Oversized Windows script generation fails
- **WHEN** a Windows project's source list or generated batch script exceeds capacity
- **THEN** generation returns an explicit error and no truncated `build-windows-amd64.bat` is written
