# Spec Delta

## MODIFIED Requirements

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
