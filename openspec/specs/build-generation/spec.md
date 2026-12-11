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
