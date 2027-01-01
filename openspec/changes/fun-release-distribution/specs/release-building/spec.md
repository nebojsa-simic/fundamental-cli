## Purpose

Build the Windows and Linux amd64 release binaries in CI with the committed build scripts, gate them on the platform smoke tests, and expose them as named workflow artifacts.

## ADDED Requirements

### Requirement: Workflow runs on main pushes and main pull requests
The release workflow (`.github/workflows/release.yml`) SHALL run on every push to `main` and on every `pull_request` targeting `main`. Both events SHALL run the same Windows and Linux build matrix, and pull request runs SHALL report each platform's result as a status check on the pull request.

#### Scenario: Push to main
- **WHEN** a commit is pushed to `main`
- **THEN** the workflow runs the Windows and Linux build jobs

#### Scenario: Pull request targeting main
- **WHEN** a pull request targeting `main` is opened or updated
- **THEN** the workflow runs the same Windows and Linux build jobs and reports their status on the pull request

#### Scenario: Push to non-main branch
- **WHEN** a commit is pushed to a branch other than `main`
- **THEN** the workflow does not run for that push

### Requirement: Release binaries are built with the committed build scripts
The workflow SHALL build the Windows and Linux amd64 binaries in a matrix job on `windows-latest` and `ubuntu-latest` by running `build-windows-amd64.bat` and `build-linux-amd64.sh` unchanged - the same `-Os`, stripped configuration developers use. Before building, each job SHALL verify that `gcc` and `strip` are available on its runner, failing if either is missing. The uploaded artifact SHALL be the binary produced by the committed-script build.

#### Scenario: Build Windows release
- **WHEN** the workflow builds on `windows-latest`
- **THEN** `gcc` and `strip` availability is verified and `build/fun-windows-amd64.exe` is produced with `-Os` and stripped

#### Scenario: Build Linux release
- **WHEN** the workflow builds on `ubuntu-latest`
- **THEN** `gcc` and `strip` availability is verified and `build/fun-linux-amd64` is produced with `-Os` and stripped

#### Scenario: Missing gcc fails the job
- **WHEN** `gcc` is unavailable on a runner even if `strip` is available
- **THEN** toolchain verification fails and that job fails before uploading an artifact

#### Scenario: Missing strip fails the job
- **WHEN** `strip` is unavailable on a runner
- **THEN** toolchain verification fails and that job fails before uploading an artifact

#### Scenario: One platform failure does not cancel the other
- **WHEN** one platform job in the matrix fails
- **THEN** the other platform job still runs to completion and reports its result

#### Scenario: Uploaded Windows binary is the committed-script build
- **WHEN** the Windows smoke test overwrites `build/fun-windows-amd64.exe` with its own rebuild
- **THEN** the committed-script binary saved before the smoke test is restored to `build/fun-windows-amd64.exe` before upload

#### Scenario: Uploaded Linux binary is the committed-script build
- **WHEN** the Linux smoke test runs `./build-linux-amd64.sh` unchanged and rebuilds `build/fun-linux-amd64`
- **THEN** the uploaded Linux artifact is that committed-script output

### Requirement: Smoke tests gate workflow artifacts
The workflow SHALL run the committed platform smoke test unchanged against the binary built by the committed build script before uploading any artifact: `smoke-test-windows-amd64.bat` on `windows-latest` and `smoke-test-linux-amd64.sh` on `ubuntu-latest`. A failing smoke test SHALL fail the job and prevent artifact upload for that platform.

#### Scenario: Smoke tests pass
- **WHEN** the platform smoke test passes against the committed-script binary
- **THEN** the job proceeds to upload its workflow artifact

#### Scenario: Smoke test fails
- **WHEN** either platform smoke test fails
- **THEN** that job fails and no artifact is uploaded for that platform

### Requirement: Built binaries are uploaded as workflow artifacts
The workflow SHALL upload each committed-script binary from `build/` using `actions/upload-artifact@v4` as a workflow artifact named exactly `fun-windows-amd64.exe` on Windows or `fun-linux-amd64` on Linux, with the single file placed at the artifact root under that asset filename. A missing expected binary SHALL fail the upload step and the job (`if-no-files-found: error`).

#### Scenario: Windows artifact
- **WHEN** the Windows job succeeds
- **THEN** a workflow artifact named `fun-windows-amd64.exe` contains `fun-windows-amd64.exe` at its root, uploaded from `build/fun-windows-amd64.exe`

#### Scenario: Linux artifact
- **WHEN** the Linux job succeeds
- **THEN** a workflow artifact named `fun-linux-amd64` contains `fun-linux-amd64` at its root, uploaded from `build/fun-linux-amd64`

#### Scenario: Missing binary fails upload
- **WHEN** the expected built binary does not exist when the upload step runs
- **THEN** the upload step fails and the job fails without uploading an artifact
