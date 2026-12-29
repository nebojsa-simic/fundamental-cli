# Spec Delta

## MODIFIED Requirements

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

## ADDED Requirements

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
