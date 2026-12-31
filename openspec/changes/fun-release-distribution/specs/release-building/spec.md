## ADDED Requirements

### Requirement: Release binaries are built with the committed build scripts
The release workflow SHALL build the Windows and Linux amd64 binaries by running `build-windows-amd64.bat` and `build-linux-amd64.sh` unchanged - the same `-Os`, stripped configuration developers use.

#### Scenario: Build Windows release
- **WHEN** the workflow builds on a Windows runner
- **THEN** `build/fun-windows-amd64.exe` is produced with `-Os` and stripped

#### Scenario: Build Linux release
- **WHEN** the workflow builds on a Linux runner
- **THEN** `build/fun-linux-amd64` is produced with `-Os` and stripped

### Requirement: Smoke tests gate publishing
The workflow SHALL run the platform smoke tests against the freshly built binary before anything is tagged or published.

#### Scenario: Smoke tests pass
- **WHEN** `smoke-test-windows-amd64.bat` and `smoke-test-linux-amd64.sh` pass against the built binaries
- **THEN** the release is published

#### Scenario: Smoke test fails
- **WHEN** either smoke test fails
- **THEN** no tag or release is created and the workflow run fails

### Requirement: Pull requests are checked before merge
The same build and smoke tests SHALL run on pull requests so breakage is caught before it reaches `main`.

#### Scenario: Pull request opened or updated
- **WHEN** a pull request targeting `main` is opened or updated
- **THEN** the build and smoke tests run and report their status on the pull request
