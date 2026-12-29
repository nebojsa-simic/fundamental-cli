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

### Requirement: Scanner includes sources from every vendored dependency
The system SHALL discover C sources in `src/` and `arch/` of every real vendor directory reported by reparse/symlink-aware package copy listing, using existing rules: `src/` unfiltered, `arch/` platform-filtered with ISA selection. Existing `vendor/fundamental` behavior SHALL be preserved.

#### Scenario: Multiple vendor directories scanned
- **WHEN** `vendor/alpha` and `vendor/beta` each contain `src/` and `arch/` C sources
- **THEN** the scan includes each vendor's `src/` sources and its platform-appropriate `arch/` sources using the selected CPU ISA rules

#### Scenario: Fundamental vendor still scanned
- **WHEN** `vendor/fundamental` exists with its `src/` and `arch/` trees
- **THEN** its sources are discovered with the same selection rules as before

### Requirement: Vendor root and vendor entry enumeration rules
Scanning SHALL check `vendor` with package copy `entry_kind` first: MISSING or non-directory (file, symlink, reparse point, other) scans zero vendors and succeeds. For a real directory root, list with package copy `list_directory`, skipping non-directory entries and names starting `.fun-` matched ASCII case-insensitively; real directories such as `.hidden` are included. A listing failure for a real vendor directory SHALL set an explicit sanitized error and fail scanning.

#### Scenario: Missing or empty vendor root succeeds
- **WHEN** `vendor/` does not exist or exists as an empty directory
- **THEN** scanning succeeds with zero vendors and no error, preserving projects without vendored dependencies

#### Scenario: Non-directory vendor root skips vendors
- **WHEN** `vendor` is a regular file, or on Linux a symbolic link, or on Windows a junction/reparse point or other non-directory entry
- **THEN** scanning succeeds with zero vendors and does not list, follow, or fail on that root

#### Scenario: Staging, backup, and mixed-case reserved entries skipped
- **WHEN** `vendor/` contains `.fun-stage-*` or `.fun-backup-*` directories containing C sources, or a real directory named `.Fun-lib`
- **THEN** those `.fun-` names matched ASCII case-insensitively are not scanned and their sources are excluded from the build

#### Scenario: Dot-prefixed dependency directory scanned
- **WHEN** `vendor/.hidden` is a real directory containing C sources
- **THEN** its `src/` and `arch/` sources are scanned and included like any other vendor dependency

#### Scenario: Linux symlink vendor entry skipped
- **WHEN** on Linux a `vendor/` entry is a symbolic link to a directory containing C sources
- **THEN** the symlink is skipped and its sources are excluded

#### Scenario: Windows junction or reparse vendor entry skipped
- **WHEN** on Windows a `vendor/` entry is a directory junction or other reparse point to a directory containing C sources
- **THEN** the junction/reparse entry is skipped and its sources are excluded

#### Scenario: Listing a real vendor directory fails explicitly
- **WHEN** the vendor root is a real directory but package copy `list_directory` fails with an I/O or access error
- **THEN** scanning sets a non-empty sanitized error message and returns the scan result without reading partial vendor contents

### Requirement: Recursive directory listing failures fail explicitly
During recursive scanning of project and vendor `src/`/`arch/` trees, failure to allocate the fixed 4096-byte directory listing buffer or any listing failure other than a genuinely missing optional directory (NOT_FOUND) — including BUFFER_TOO_SMALL listing overflow and I/O/access errors — SHALL set a non-empty sanitized scan error message and stop scanning. Absent optional source directories are skipped; no directory's sources are silently dropped.

#### Scenario: Listable directory overflow fails explicitly
- **WHEN** a scanned directory contains enough entries that the fixed 4096-byte listing buffer overflows (for example about 300 short-named `.c` files)
- **THEN** scanning sets a non-empty sanitized error message instead of silently dropping that directory's sources

#### Scenario: Listing I/O or allocation failure fails explicitly
- **WHEN** recursive scanning encounters a directory listing I/O/access error other than NOT_FOUND, or allocation of the fixed 4096-byte listing buffer fails
- **THEN** scanning sets a non-empty sanitized error message and stops rather than silently dropping sources

#### Scenario: Missing optional source directories skipped
- **WHEN** the project or a vendor has no `src/` or `arch/` directory (NOT_FOUND)
- **THEN** scanning skips that genuinely absent optional directory without setting an error

### Requirement: Scan capacity limits fail explicitly
Scanning SHALL fail with a non-empty sanitized error message when vendor count exceeds `MAX_VENDOR_DEPS` (32), selected source count exceeds `MAX_SOURCE_FILES` (256), ISA-specific source count exceeds `MAX_ISA_SOURCES` (8), any ISA object name (project or vendor) reaches its 256-byte buffer limit, a scanned source path reaches its 512-byte buffer limit, or path storage exceeds 16384 bytes (`MAX_PATH_STORAGE`/`MAX_SOURCES_LENGTH`). Truncating or silently dropping vendors or sources is forbidden.

#### Scenario: Vendor directory count overflow
- **WHEN** a project contains 33 real vendor dependency directories (`vendor/v00` through `vendor/v32`)
- **THEN** scanning fails with a non-empty sanitized error message rather than scanning only the first 32

#### Scenario: Selected source count overflow
- **WHEN** a project and its vendors contain 257 short selected C sources such as `src/s000.c` through `src/s256.c`
- **THEN** scanning fails with a non-empty sanitized error message rather than dropping sources after 256

#### Scenario: ISA source count overflow
- **WHEN** project and vendor `arch/math` trees select 9 or more short ISA-specific sources such as `arch/math/avx2/f0.c` through `f8.c` (`MAX_ISA_SOURCES = 8`)
- **THEN** scanning fails with a non-empty sanitized error message rather than dropping ISA sources

#### Scenario: Project ISA object name buffer overflow
- **WHEN** a project ISA source has a 238-byte stem (a 240-character filename `<stem>.c` under `arch/math/avx2/`, whose relative path is 15 + 240 = 255 bytes, below the Windows legacy 258-byte listing limit) so its object name `build/math_avx2_<stem>.o` is 238 + 18 = 256 bytes (`build/math_avx2_` is 16 bytes plus stem plus `.o` 2 bytes)
- **THEN** scanning fails with a non-empty sanitized error message rather than truncating the project ISA object name

#### Scenario: Vendor ISA object name buffer overflow
- **WHEN** a vendor-qualified ISA object name reaches its 256-byte buffer limit while its source tree remains reachable within platform listing limits (for example a 100-character vendor name with a 130-byte stem, a 132-character `<stem>.c` filename under `arch/math/avx2/`: relative path 7 + 100 + 16 + 132 = 255 bytes; object `build/math_vendor_<100>_avx2_<130>.o` is 18 + 100 + 6 + 130 + 2 = 256 bytes)
- **THEN** scanning fails with a non-empty sanitized error message rather than truncating the vendor ISA object name

#### Scenario: Source path buffer overflow on Linux fixture
- **WHEN** on Linux a listable parent directory whose relative path is below 512 bytes contains a source file whose composed relative source path reaches 512 bytes using nested components each at most 255 bytes (for example 4 nested directories plus a long filename, so parent listing succeeds while the full file path is >=512 bytes; a platform-conditioned Linux fixture, since Windows legacy listing MAX_PATH cannot reach this limit)
- **THEN** scanning composes and checks the full file path and fails with the documented sanitized error message beginning `Scanned source path exceeds 512 bytes` (or equivalent documented prefix) rather than silently dropping the file

#### Scenario: Path storage overflow across feasible short-component paths
- **WHEN** short nested-component relative paths across at most 256 sources total more than 16384 stored bytes (for example about 240 files with ~70-byte relative paths, cwd-independent under Windows legacy MAX_PATH: 240 x 70 = 16,800 > 16,384)
- **THEN** scanning fails with a non-empty sanitized error message rather than storing a truncated path or dropping a source

### Requirement: Scan error messages sanitize paths
Scan error messages SHALL use the existing sanitized escaping for affected/rejected paths: printable ASCII stays readable, non-printable/control bytes (including ESC, CR, LF, `0x01-0x1F`, `0x7F`) are escaped as `\xNN` with uppercase hex, and no raw control bytes appear. This applies to listing errors, duplicate ISA object paths, and capacity overflow messages.

#### Scenario: Control bytes in scan error path escaped
- **WHEN** a scan error (listing failure, duplicate ISA object path, or overflow) names a path containing control or ANSI escape bytes
- **THEN** the `error_message` contains the `\xNN` escaped form and no raw control bytes

#### Scenario: Printable duplicate path readable
- **WHEN** a duplicate ISA object path error names printable ASCII paths such as `build/math_vendor_a_avx2_avx512_x.o`
- **THEN** the sanitized error message shows the printable duplicate path readably
