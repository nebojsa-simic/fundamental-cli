# linux-bootstrap-build Specification

## Purpose

Defines the behavior of the repository's hand-maintained Linux bootstrap build script, which builds the fundamental CLI itself from source without relying on a prebuilt `fun` binary.

## Requirements

### Requirement: Linux bootstrap build covers Windows bootstrap sources
The root `build-linux-amd64.sh` SHALL compile the same project and installed fundamental modules as `build-windows-amd64.bat`, substituting `linux-amd64` architecture units and the Linux startup unit for their Windows counterparts and omitting Windows-only flags and link libraries (`-e mainCRTStartup`, `-mconsole`, `-lkernel32`, `-lws2_32`, `-ladvapi32`).

#### Scenario: Project sources are built on Linux
- **WHEN** `build-linux-amd64.sh` runs from the repository root
- **THEN** it compiles every project source file included by `build-windows-amd64.bat`, including commands, dependency/package management support, and build subsystem units

#### Scenario: Vendored modules are built on Linux
- **WHEN** `build-linux-amd64.sh` runs
- **THEN** it compiles and links the full fundamental module set installed under `vendor/fundamental` and used by the Windows bootstrap (including archive, compression, crypto, DNS, filesystem, HTTP, signals, stream, and TLS units) from `linux-amd64` architecture files

#### Scenario: Linux startup is used
- **WHEN** `build-linux-amd64.sh` builds the executable
- **THEN** it uses `vendor/fundamental/arch/startup/linux-amd64/linux.c` instead of the Windows startup unit

#### Scenario: Math ISA objects are compiled and linked
- **WHEN** `build-linux-amd64.sh` runs
- **THEN** it compiles `vendor/fundamental/arch/math/avx2/vector.c` into `build/math_avx2_vector.o` and `vendor/fundamental/arch/math/avx512/vector.c` into `build/math_avx512_vector.o` using `-c --std=c17 -Os -fno-math-errno -I . -I include -I src -I vendor/fundamental/include` plus `-mavx2 -mfma` (AVX2) or `-mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma` (AVX512), links both objects, and produces `build/fun-linux-amd64`

### Requirement: Linux bootstrap build is freestanding
`build-linux-amd64.sh` SHALL pass `-nostdlib` and `-ffreestanding` in the main GCC compile/link invocation (ISA math compile steps intentionally excluded) so no C runtime is assumed on Linux.

#### Scenario: Freestanding flags are passed to GCC
- **WHEN** the script invokes GCC for the main compile/link step
- **THEN** the command includes `-nostdlib` and `-ffreestanding`

#### Scenario: Built binary runs without a C runtime
- **WHEN** the build succeeds on Linux
- **THEN** `./build/fun-linux-amd64 version` executes successfully

### Requirement: Linux bootstrap build fails fast on errors
`build-linux-amd64.sh` SHALL stop at the first failing command, exit with a non-zero status, and only print the completion message after successful linking and stripping.

#### Scenario: Compile or link failure
- **WHEN** any compile or link command fails
- **THEN** the script exits non-zero, does not run `strip`, and does not print `Build complete`

#### Scenario: Strip failure
- **WHEN** `strip` fails after a successful link
- **THEN** the script exits non-zero and does not print `Build complete`

#### Scenario: Successful build
- **WHEN** all build commands succeed
- **THEN** the script exits 0 and prints `Build complete: build/fun-linux-amd64`
