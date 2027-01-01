## Purpose

Build the Windows and Linux amd64 release binaries in CI with the committed build scripts, gate them on the platform smoke tests, and expose them as named workflow artifacts.

## ADDED Requirements

### Requirement: Workflow runs on main pushes and main pull requests
The release workflow (`.github/workflows/release.yml`) SHALL run on every push to `main` and on every `pull_request` targeting `main`. Pull request runs SHALL build `github.sha` (the pull request merge commit) on Windows and Linux and report each platform as a status check. Push runs SHALL derive their Windows/Linux matrix legs from the release plan: one leg per platform per planned release, and no build legs when the plan has none (retry-only or skip-only plans).

#### Scenario: Push to main
- **WHEN** a commit is pushed to `main` and the release plan contains one or more planned releases
- **THEN** the workflow runs one Windows and one Linux build leg per planned release, each building that release's commit

#### Scenario: Push to main with no planned builds
- **WHEN** a push plan has no build matrix entries (for example only `[skip release]` commits or retry-only dangling-tag entries)
- **THEN** the `build` job is skipped and no build or smoke test runs for that push

#### Scenario: Pull request targeting main
- **WHEN** a pull request targeting `main` is opened or updated
- **THEN** the workflow runs the Windows and Linux build jobs for `github.sha` (the pull request merge commit) and reports their status on the pull request

#### Scenario: Push to non-main branch
- **WHEN** a commit is pushed to a branch other than `main`
- **THEN** the workflow does not run for that push

### Requirement: Build job names distinguish pull requests and releases
The `build` job SHALL set its display name dynamically from the matrix: pull request entries SHALL be named `Build (windows-latest)` and `Build (ubuntu-latest)` so branch-protection checks stay stable, and release entries SHALL include the release version and platform (`Build vX.Y.Z (windows-latest)` / `Build vX.Y.Z (ubuntu-latest)`).

#### Scenario: Pull request check names
- **WHEN** the build matrix runs on a pull request
- **THEN** the job names are `Build (windows-latest)` and `Build (ubuntu-latest)`

#### Scenario: Release job names
- **WHEN** the build matrix runs for planned release `vX.Y.Z`
- **THEN** the job names are `Build vX.Y.Z (windows-latest)` and `Build vX.Y.Z (ubuntu-latest)`, distinct from other releases in the same run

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
The workflow SHALL upload each committed-script binary from `build/` using `actions/upload-artifact@v4` with `overwrite: true` and the single file at the artifact root under its asset filename. Pull request artifacts SHALL be named exactly `fun-windows-amd64.exe` / `fun-linux-amd64`; release artifacts SHALL be named `vX.Y.Z-fun-windows-amd64.exe` / `vX.Y.Z-fun-linux-amd64`. A missing expected binary SHALL fail the upload step and job (`if-no-files-found: error`).

#### Scenario: Windows artifact on pull request
- **WHEN** the Windows matrix leg succeeds on a pull request run
- **THEN** a workflow artifact named `fun-windows-amd64.exe` contains `fun-windows-amd64.exe` at its root, uploaded from `build/fun-windows-amd64.exe`

#### Scenario: Linux artifact on pull request
- **WHEN** the Linux matrix leg succeeds on a pull request run
- **THEN** a workflow artifact named `fun-linux-amd64` contains `fun-linux-amd64` at its root, uploaded from `build/fun-linux-amd64`

#### Scenario: Windows artifact for release
- **WHEN** the Windows matrix leg succeeds for planned release `vX.Y.Z`
- **THEN** a workflow artifact named `vX.Y.Z-fun-windows-amd64.exe` contains `fun-windows-amd64.exe` at its root, uploaded from `build/fun-windows-amd64.exe`

#### Scenario: Linux artifact for release
- **WHEN** the Linux matrix leg succeeds for planned release `vX.Y.Z`
- **THEN** a workflow artifact named `vX.Y.Z-fun-linux-amd64` contains `fun-linux-amd64` at its root, uploaded from `build/fun-linux-amd64`

#### Scenario: Re-run re-uploads artifact with overwrite
- **WHEN** a later attempt of the same workflow run re-uploads an artifact with the same name
- **THEN** `overwrite: true` replaces the existing run-scoped artifact instead of failing with a conflict

#### Scenario: Missing binary fails upload
- **WHEN** the expected built binary does not exist when the upload step runs
- **THEN** the upload step fails and the job fails without uploading an artifact
