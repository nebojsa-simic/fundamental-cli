## ADDED Requirements

### Requirement: Version is defined in fun.ini
The release version SHALL be defined by the `version` key in `fun.ini` and SHALL be injected into the binary at build time by the build scripts.

#### Scenario: Build reports the fun.ini version
- **WHEN** `fun` is built with `build-windows-amd64.bat` or `build-linux-amd64.sh` and `fun.ini` contains `version = 1.2.3`
- **THEN** `fun version` prints `fun v1.2.3`

#### Scenario: Regenerated build scripts keep the define
- **WHEN** `fun build` regenerates the build scripts
- **THEN** the generated scripts still inject the `fun.ini` version

#### Scenario: No hardcoded version
- **WHEN** `cmd_version.c` is inspected
- **THEN** it contains no literal version string

### Requirement: fun version reports the vendored fundamental version
`fun version` SHALL report the fundamental version recorded in `vendor/fundamental/VERSION` instead of a hardcoded value.

#### Scenario: VERSION file present
- **WHEN** `vendor/fundamental/VERSION` exists at build time
- **THEN** `fun version` prints that version as the built-with fundamental version

#### Scenario: VERSION file absent
- **WHEN** `vendor/fundamental/VERSION` does not exist at build time
- **THEN** `fun version` prints `unknown` for the fundamental version
