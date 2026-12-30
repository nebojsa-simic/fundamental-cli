# build-generation Specification

## Purpose

Documents the multi-vendor generalization of generated platform build scripts: every installed `vendor/<name>` dependency contributes include paths and vendor-qualified unique ISA object names.

## ADDED Requirements

### Requirement: Vendor dependency include paths
Generated platform build scripts SHALL include `-I vendor/<name>/include` for every real directory `vendor/<name>` (including `vendor/fundamental` and dot-prefixed dependency names such as `.hidden`) on every compile step, including ISA-specific steps, and on the final link command. Entries whose names start with `.fun-` matched ASCII case-insensitively and non-directory entries SHALL NOT be included.

#### Scenario: Multiple vendor dependencies included
- **WHEN** a project contains `vendor/alpha`, `vendor/fundamental`, and `vendor/beta` and build generation runs on the current platform
- **THEN** the generated platform script passes `-I vendor/alpha/include`, `-I vendor/fundamental/include`, and `-I vendor/beta/include` to every compile step, including ISA-specific steps, and to the final link command

#### Scenario: Staging, backup, and mixed-case entries excluded
- **WHEN** `vendor/` contains staging or backup entries such as `.fun-stage-0000000000000000-0` and `.fun-backup-0000000000000000-0`, or a real directory named `.Fun-lib`
- **THEN** no include flag is generated for those `.fun-`/`.Fun-` entries and their contents are not scanned

#### Scenario: Dot-prefixed dependency directory included
- **WHEN** `vendor/` contains a real dependency directory named `.hidden` with `include/` and source trees
- **THEN** the generated platform script includes `-I vendor/.hidden/include` on all compile steps and the final link command, and its sources are scanned like any other vendor dependency

### Requirement: Vendor-qualified ISA objects and explicit failures
ISA object file names SHALL be unique across project and vendor sources: project sources use `build/math_<isa>_<stem>.o` and vendor sources use `build/math_vendor_<name>_<isa>_<stem>.o`. Scanning SHALL detect duplicate ISA object paths and SHALL fail generation explicitly with a sanitized error when vendor count, source count, ISA count, object name, source path, or path storage exceeds its capacity, writing no script and never truncating.

#### Scenario: Two vendors with same ISA basename produce distinct objects
- **WHEN** `vendor/alpha` and `vendor/beta` both contain `arch/math/avx2/vector.c` for an avx2 target on the current platform
- **THEN** the generated script compiles them to distinct objects such as `build/math_vendor_alpha_avx2_vector.o` and `build/math_vendor_beta_avx2_vector.o`, with both objects included in the link command

#### Scenario: Duplicate ISA object path rejected
- **WHEN** two scanned sources resolve to the same vendor-qualified ISA object path
- **THEN** scanning detects the duplicate object path, fails with an explicit error message naming the duplicate, and writes no script

#### Scenario: Unicode vendor name rejected
- **WHEN** a project contains a vendor directory named `café` and build generation runs
- **THEN** generation fails with an explicit error identifying the rejected vendor include path and writes no build script

#### Scenario: Capacity overflow writes no script
- **WHEN** a project exceeds a scanner capacity limit such as more than 32 real vendor directories or more than 256 selected sources
- **THEN** generation fails explicitly with a sanitized error and writes no build script rather than truncating or dropping vendors or sources
