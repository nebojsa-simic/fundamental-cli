## Purpose

Discovers C source files in the project and vendored library and selects platform- and ISA-appropriate files for the build.

## Requirements

### Requirement: System scans for C source files
The system SHALL recursively discover `.c` files in `src/` directory.

#### Scenario: Find source files
- **WHEN** scanning for sources
- **THEN** all `src/**/*.c` files are discovered via real directory traversal (not a hardcoded list)

#### Scenario: Handle empty src
- **WHEN** `src/` contains no `.c` files
- **THEN** build script uses only entry point

#### Scenario: Include command files
- **WHEN** `commands/*.c` files exist
- **THEN** they are included in build

#### Scenario: Discover nested subdirectories
- **WHEN** `src/` contains subdirectories (e.g., `src/build/`, `src/commands/`, `src/test/`)
- **THEN** all `.c` files in all subdirectories are discovered and included

### Requirement: Scanner recognizes ISA-variant directories
The system SHALL recognize ISA-variant directories under `arch/math/` (`scalar`, `avx2`, `avx512`) and include only the math kernel files belonging to the selected CPU target. Files inside these directories SHALL be selected solely by the CPU target, bypassing the platform and foreign-OS suffix filters.

#### Scenario: Scalar target
- **WHEN** the CPU target is `scalar`
- **THEN** the `arch/math/scalar/` math kernel files are included and the `avx2` and `avx512` files are excluded

#### Scenario: avx2 target
- **WHEN** the CPU target is `avx2`
- **THEN** the `arch/math/avx2/` math kernel files are included and the `scalar` and `avx512` files are excluded

#### Scenario: avx512 target
- **WHEN** the CPU target is `avx512`
- **THEN** the `arch/math/avx512/` and the non-mxfp4 `arch/math/avx2/` math kernel files are included, and the scalar and `avx2` mxfp4 files are excluded

### Requirement: math_kernels is always scanned
The system SHALL include the `math_kernels.c` source in the build rather than excluding it.

#### Scenario: math_kernels included
- **WHEN** `fun build` scans the vendored fundamental library
- **THEN** `math_kernels.c` is included in the build
