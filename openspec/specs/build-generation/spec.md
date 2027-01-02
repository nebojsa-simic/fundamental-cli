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
Generated platform build scripts SHALL include `-I vendor/<name>/include` for every real directory `vendor/<name>` (including `vendor/fundamental` and valid dot-prefixed names such as `.hidden`) on every compile step, including ISA-specific compile steps, and on the final link command. Entries whose names start with `.fun-` matched ASCII case-insensitively (reserved staging/backup names) and non-directory entries SHALL NOT be included.

#### Scenario: Include vendor fundamental
- **WHEN** a build script is generated for a project containing `vendor/fundamental`
- **THEN** every compile step, including ISA-specific steps, and the final link command include `-I vendor/fundamental/include`

#### Scenario: Link vendor sources
- **WHEN** a build script is generated for a project containing `vendor/fundamental`
- **THEN** it includes startup, platform, async, process, file, filesystem, console, string, and array fundamental source and arch files

#### Scenario: Multiple vendor dependencies included
- **WHEN** a project contains `vendor/alpha`, `vendor/fundamental`, and `vendor/beta` and build generation runs on the current platform
- **THEN** the generated platform script (Windows batch or Linux shell) passes `-I vendor/alpha/include`, `-I vendor/fundamental/include`, and `-I vendor/beta/include` to every compile step, including ISA-specific compile steps, and to the final link command

#### Scenario: Staging, backup, and mixed-case entries excluded
- **WHEN** `vendor/` contains generated staging or backup entries such as `.fun-stage-0000000000000000-0` and `.fun-backup-0000000000000000-0`, or a real directory named `.Fun-lib`
- **THEN** no include flag is generated for those `.fun-`/`.Fun-` entries (matched ASCII case-insensitively) and their contents are not scanned

#### Scenario: Dot-prefixed dependency directory included
- **WHEN** `vendor/` contains a real dependency directory named `.hidden` with `include/` and source trees
- **THEN** the generated platform script includes `-I vendor/.hidden/include` on all compile steps and the final link command, and its sources are scanned like any other vendor dependency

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

### Requirement: Unsupported vendor directory names fail generation explicitly
Vendor directories participating in generation SHALL be subject to the existing scanned-path validation allowlist. A vendor directory whose name is not allowed (for example a Unicode name) SHALL cause generation to fail with an explicit error identifying the rejected path while sanitizing non-printable bytes, and no build script SHALL be written.

#### Scenario: Unicode vendor name rejected
- **WHEN** a project contains a vendor directory named `café` and build generation runs on Windows or Linux
- **THEN** generation fails with an explicit error identifying the rejected vendor include path and writes no build script

#### Scenario: Allowed ASCII vendor names generate normally
- **WHEN** a project contains vendor directories named `alpha`, `my-lib`, and `fundamental` and build generation runs on the current platform
- **THEN** generation succeeds and writes the platform build script containing include flags for all three

### Requirement: Vendor-qualified ISA object naming and duplicate detection
ISA object file names SHALL be unique across project and vendor sources: project sources use `build/math_<isa>_<stem>.o` and vendor sources use `build/math_vendor_<name>_<isa>_<stem>.o`, validated by the existing allowlist. Scanning SHALL detect duplicate ISA object paths (including delimiter collisions) and fail with an explicit error naming the duplicate and generate no script. Checked-in root bootstrap scripts are exempt and keep their existing object names.

#### Scenario: Two vendors with same ISA basename produce distinct objects
- **WHEN** `vendor/alpha` and `vendor/beta` both contain `arch/math/avx2/vector.c` for an avx2 target on the current platform
- **THEN** the generated script compiles them to distinct objects such as `build/math_vendor_alpha_avx2_vector.o` and `build/math_vendor_beta_avx2_vector.o`, with both objects included in the link command

#### Scenario: Project and vendor same ISA basename produce distinct objects
- **WHEN** the project `arch/math/avx2/vector.c` and `vendor/fundamental/arch/math/avx2/vector.c` are both selected
- **THEN** the generated script uses `build/math_avx2_vector.o` for the project source and a distinct `build/math_vendor_fundamental_avx2_vector.o` for the vendor source

#### Scenario: Delimiter collision in ISA object names rejected
- **WHEN** under `cpu = avx512`, `vendor/a` contains `arch/math/avx2/avx512_x.c` and `vendor/a_avx2` contains `arch/math/avx512/x.c` and both resolve to the same object name `build/math_vendor_a_avx2_avx512_x.o`
- **THEN** scanning detects the duplicate object path, fails with an explicit error message naming the duplicate, and writes no script

#### Scenario: Checked-in root bootstrap scripts keep existing object names
- **WHEN** the checked-in root `build-windows-amd64.bat` and `build-linux-amd64.sh` are built
- **THEN** they keep their existing `build/math_avx2_vector.o` and `build/math_avx512_vector.o` bootstrap object names and remain exempt from generated object naming, with only `src/package/github.c` added

### Requirement: Scan error prevents script generation
Generation SHALL fail with an explicit sanitized error and write no build script whenever scanning reports a non-empty error message, including directory listing/entry-kind failures, duplicate ISA object paths, and the scan capacity overflows defined by source-scanning. No partial or truncated script SHALL be written. Unsupported vendor directory names remain generation-validation errors handled by the unsupported vendor directory names requirement.

#### Scenario: Scan error prevents script generation
- **WHEN** scanning reports a non-empty error message for a vendor-root/recursive directory listing or entry-kind failure, duplicate ISA object path, or source-scanning capacity overflow
- **THEN** generation returns an error result with that sanitized message and writes no build script

#### Scenario: Directory listing overflow prevents script generation
- **WHEN** a scanned directory has enough entries (for example about 300 short-named files) that scanning reports a fixed 4096-byte listing-buffer overflow error
- **THEN** generation fails with the sanitized error message and writes no script

#### Scenario: Capacity overflow prevents script generation
- **WHEN** a project exceeds a scan capacity limit defined by source-scanning (for example more vendor directories than `MAX_VENDOR_DEPS` or selected sources than `MAX_SOURCE_FILES`)
- **THEN** generation fails explicitly and writes no build script rather than truncating or dropping vendors or sources

### Requirement: Build-script version values are allowlisted

Generated, scaffolded, and committed root build scripts SHALL read raw `fun.ini` `version` and first-line `vendor/fundamental/VERSION` values without evaluating shell/batch expansions (including Windows delayed expansion `!VAR!`) or whitespace-tokenizing the value, trim surrounding whitespace/quotes per existing semantics, and accept only 1..255 bytes matching `^[A-Za-z0-9._+/-]+$` before embedding into compiler defines; otherwise substitute `unknown`.

#### Scenario: Safe version values are embedded

- **WHEN** `fun.ini` has `version = 1.2.3-rc.1+build` and `vendor/fundamental/VERSION` first line is `v0.3.1` or a 40-hex commit
- **THEN** generated, scaffolded, and root build scripts define `FUN_VERSION_STRING` and `FUN_FUNDAMENTAL_VERSION_STRING` with those exact safe values and builds succeed

#### Scenario: Malicious dependency VERSION becomes unknown without execution

- **WHEN** `vendor/fundamental/VERSION` first line is `x"&whoami>pwn.txt&`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define `FUN_FUNDAMENTAL_VERSION_STRING` as `unknown`, no command from the value executes and no `pwn.txt` is created, and the `VERSION` file bytes remain verbatim

#### Scenario: Malicious fun.ini version becomes unknown without execution

- **WHEN** `fun.ini` has `version = x"&whoami>pwn.txt&`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define `FUN_VERSION_STRING` as `unknown`, no command from the value executes, and no `pwn.txt` is created

#### Scenario: Delayed-expansion placeholder is not evaluated

- **WHEN** `vendor/fundamental/VERSION` first line or `fun.ini` `version` value is `!SECRET!` and the build environment sets a safe-token-shaped `SECRET` variable (for example `ghs_SuperSecretToken123`)
- **THEN** Windows and Linux generated, scaffolded, and root build scripts treat the raw literal value as disallowed, define the affected macro as `unknown`, and the environment value never appears in compiler arguments or defines

#### Scenario: Embedded whitespace is rejected, not truncated

- **WHEN** a `fun.ini` `version` or `vendor/fundamental/VERSION` value is `a b` (internal whitespace)
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define the affected macro as `unknown`, never the truncated token `a`

#### Scenario: Partial exclamation marks are rejected, not stripped

- **WHEN** a `fun.ini` `version` or `vendor/fundamental/VERSION` value is `a!b`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define the affected macro as `unknown`, never `ab`

#### Scenario: Absent, empty, or overlong version becomes unknown

- **WHEN** a version value is absent, empty, or longer than 255 bytes
- **THEN** the corresponding `FUN_VERSION_STRING` or `FUN_FUNDAMENTAL_VERSION_STRING` define is `unknown`
