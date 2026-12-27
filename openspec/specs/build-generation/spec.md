## Purpose

Generates platform-specific build scripts that compile the discovered sources into the output binary.

## Requirements

### Requirement: System generates build scripts when missing
The system SHALL create platform-specific build scripts by scanning source files.

#### Scenario: Scan source files
- **WHEN** generating build script
- **THEN** system recursively scans `src/**/*.c` for source files

#### Scenario: Generate Windows batch file
- **WHEN** build script is needed on Windows
- **THEN** `build-windows-amd64.bat` is created with GCC commands that output the binary to `build/app-windows-amd64.exe`

#### Scenario: Generate Linux shell script
- **WHEN** build script is needed on Linux
- **THEN** `build-linux-amd64.sh` is created with GCC commands that output the binary to `build/app-linux-amd64`

### Requirement: Generated scripts create output directory
The system SHALL ensure generated build scripts create the `build/` output directory before compiling.

#### Scenario: Windows script creates build directory
- **WHEN** `build-windows-amd64.bat` is executed
- **THEN** the script runs `if not exist build mkdir build` before the GCC command

#### Scenario: Linux script creates build directory
- **WHEN** `build-linux-amd64.sh` is executed
- **THEN** the script runs `mkdir -p build` before the GCC command

### Requirement: Generated scripts include vendor paths
Build scripts SHALL include proper paths to vendored fundamental library.

#### Scenario: Include vendor fundamental
- **WHEN** build script is generated
- **THEN** it includes `-I vendor/fundamental/include`

#### Scenario: Link vendor sources
- **WHEN** build script is generated
- **THEN** it includes startup, platform, async, process, file, filesystem, console, string, and array fundamental source and arch files

### Requirement: ISA sources are compiled with per-file flags
The system SHALL generate a separate compile step, with the project include dirs and C standard, for each math kernel source that requires ISA-specific compiler flags.

#### Scenario: avx2 flags
- **WHEN** the CPU target is `avx2`
- **THEN** the generated script compiles the `avx2` math kernel sources with `-mavx2 -mfma` and the same `--std=c17` and `-I` include dirs as the main compilation

#### Scenario: avx512 flags
- **WHEN** the CPU target is `avx512`
- **THEN** the generated script compiles the `avx512` math kernel source with `-mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma` and the `avx2` source with `-mavx2 -mfma`

#### Scenario: scalar needs no per-file flags
- **WHEN** the CPU target is `scalar`
- **THEN** the scalar math kernel sources are compiled in the main compilation step without a separate object step

### Requirement: ISA link flags are applied to the final link
The system SHALL append the selected ISA tier's link flags to the final link command and include the compiled ISA objects.

#### Scenario: link avx512
- **WHEN** the CPU target is `avx512`
- **THEN** the final link command includes `-mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma` and the compiled ISA objects

#### Scenario: link avx2
- **WHEN** the CPU target is `avx2`
- **THEN** the final link command includes `-mavx2 -mfma` and the compiled ISA objects

#### Scenario: link scalar
- **WHEN** the CPU target is `scalar`
- **THEN** the final link command includes no ISA link flags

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
