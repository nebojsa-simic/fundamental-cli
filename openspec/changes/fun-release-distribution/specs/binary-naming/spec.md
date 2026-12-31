## ADDED Requirements

### Requirement: Binaries follow naming convention
Release assets SHALL use platform-specific naming so it is unambiguous which binary is which.

#### Scenario: Name Windows binary
- **WHEN** the Windows binary is built
- **THEN** it is named `fun-windows-amd64.exe`

#### Scenario: Name Linux binary
- **WHEN** the Linux binary is built
- **THEN** it is named `fun-linux-amd64`

#### Scenario: No other platforms
- **WHEN** a release is published
- **THEN** it contains only the Windows amd64 and Linux amd64 binaries (macOS and arm64 are not published)

### Requirement: Every binary has a checksum file
#### Scenario: Checksum assets
- **WHEN** a release is published
- **THEN** each binary is accompanied by a `<binary-name>.sha256` file containing its SHA-256 digest
