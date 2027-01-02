# vendor-bootstrap Specification

## Purpose

Defines how the vendorless fundamental-cli repository pins fundamental in its flat root manifest, bootstraps the released `fun` binary and dependencies from that manifest, wires bootstrap into build and release entry points, and supports local fundamental development through `git+file://`.

## Requirements

### Requirement: Root manifest pins fundamental and vendor directory is untracked

The repository SHALL NOT track files under `vendor/` and SHALL ignore `/vendor/` in `.gitignore`. Root `fun.ini` SHALL be a flat manifest with project settings `name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, and `cpu`, plus exactly one dependency line `fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=57b015ad8d32cbb278677e5fa5373bfb965e861c1db3db00e1e13213228e922a`.

#### Scenario: Vendor directory is untracked

- **WHEN** the repository file list and `.gitignore` are inspected
- **THEN** no path under `vendor/` is tracked and `.gitignore` contains `/vendor/`

#### Scenario: Root manifest is flat and pinned

- **WHEN** root `fun.ini` is parsed by the flat manifest reader
- **THEN** it contains exactly these lines in order: `name = fun`, `version = 0.3.4`, `description = CLI tool for building fundamental library projects`, `entry = src/main.c`, `output = fun`, `standard = -nostdlib`, `flags = -fno-builtin -fno-exceptions`, `cpu = avx512`, a blank line, `; dependencies`, and the pinned fundamental dependency line, with no section headers

#### Scenario: Version rewrite preserves flat manifest

- **WHEN** `.github/scripts/set-fun-ini-version.sh fun.ini 0.4.0` runs on the root manifest
- **THEN** only the `version = 0.4.0` line changes while the settings and pinned fundamental dependency remain byte-identical

#### Scenario: Root build works after install

- **WHEN** dependencies are installed by bootstrap and `fun build` runs in the repository root
- **THEN** it produces `build/fun-windows-amd64.exe` on Windows or `build/fun-linux-amd64` on Linux from the flat manifest settings, regenerating the platform build script, and the binary reports `fun v<version>` and `Built with fundamental library <tag>` from `vendor/fundamental/VERSION`

### Requirement: Bootstrap scripts download and verify released fun

`bootstrap-fun.sh` (Linux) and `bootstrap-fun.ps1` (Windows) SHALL read root `fun.ini` `version` (`X.Y.Z`), download the `fun-<platform>` and `.sha256` assets for release `v<version>`, verify SHA-256 against the checksum's first token, and save verified bytes as repo-root `fun` (executable) or `fun.exe`; failure SHALL exit non-zero without replacing the binary or running install.

#### Scenario: Linux bootstrap downloads and verifies binary

- **WHEN** `bootstrap-fun.sh` runs in a repository root whose `fun.ini` has `version = 0.3.4` and the release assets match their `.sha256` files
- **THEN** it downloads `fun-linux-amd64` and `fun-linux-amd64.sha256`, verifies the digest, saves an executable repo-root `fun`, and exits 0

#### Scenario: Windows bootstrap downloads and verifies binary

- **WHEN** `bootstrap-fun.ps1` runs in a repository root whose `fun.ini` has `version = 0.3.4` and the release assets match their `.sha256` files
- **THEN** it downloads `fun-windows-amd64.exe` and `fun-windows-amd64.exe.sha256`, verifies the digest with SHA-256, saves repo-root `fun.exe`, and exits 0

#### Scenario: Bootstrap stages files beside destination and replaces atomically

- **WHEN** bootstrap downloads and verifies the binary
- **THEN** it writes downloads to unique temporary files in the repository root directory (same directory as the destination), verifies them, renames/replaces only the destination `fun` or `fun.exe` within that directory after verification, and removes temporary files on success and failure

#### Scenario: Windows bootstrap verifies under Windows PowerShell 5.1 with inherited PSModulePath

- **WHEN** `bootstrap-fun.ps1` runs under Windows PowerShell 5.1 launched through `cmd.exe` from a PowerShell 7 environment whose `PSModulePath` includes PowerShell 7 module directories
- **THEN** it computes SHA-256 via the .NET cryptography API without requiring the `Get-FileHash` cmdlet and correctly accepts matching or rejects mismatching checksums

#### Scenario: Checksum mismatch fails without saving binary

- **WHEN** the downloaded asset bytes do not match the `.sha256` digest
- **THEN** bootstrap reports a digest error, exits non-zero, leaves any existing `fun`/`fun.exe` untouched, and does not run `fun install`

#### Scenario: Malformed checksum fails without saving binary

- **WHEN** the downloaded `.sha256` asset has no first token, fewer or more than 64 hexadecimal characters there, or non-hex characters
- **THEN** bootstrap reports a malformed checksum error, exits non-zero, leaves any existing `fun`/`fun.exe` untouched, and does not run `fun install`

#### Scenario: Asset download failure leaves existing binary untouched

- **WHEN** downloading the platform binary or its `.sha256` asset fails with an HTTP error such as 404 or a network/transport error
- **THEN** bootstrap reports a download error, exits non-zero, leaves any existing `fun`/`fun.exe` untouched, and does not run `fun install`

#### Scenario: Missing or invalid version fails before download

- **WHEN** root `fun.ini` is missing, has no `version` setting, or its version is not `X.Y.Z`
- **THEN** bootstrap reports an error and exits non-zero without downloading assets or running `fun install`

#### Scenario: Version comes from root manifest

- **WHEN** root `fun.ini` `version` is changed to another released version and bootstrap runs
- **THEN** bootstrap downloads that version's release assets without any hardcoded version or digest constant

### Requirement: Bootstrap runs pinned dependency install

After saving the verified binary, bootstrap SHALL change its working directory to the repository root and run `<repo-root>/fun install` (or `<repo-root>/fun.exe install` on Windows) from that root using root `fun.ini`, restore the caller's directory when returning (or exit after cleanup on failure), and propagate a non-zero exit on install failure.

#### Scenario: Linux bootstrap installs dependencies

- **WHEN** `bootstrap-fun.sh` verifies and saves `./fun`
- **THEN** it runs `./fun install` from the repository root, `vendor/fundamental` is populated with `VERSION` and `.fun-installed`, and exit status is 0

#### Scenario: Windows bootstrap installs dependencies

- **WHEN** `bootstrap-fun.ps1` verifies and saves `fun.exe`
- **THEN** it runs `fun.exe install` from the repository root, `vendor\fundamental` is populated with `VERSION` and `.fun-installed`, and exit status is 0

#### Scenario: Bootstrap invoked outside repository root

- **WHEN** `bootstrap-fun.sh` or `bootstrap-fun.ps1` is invoked by absolute path while the caller's working directory is outside the repository root
- **THEN** it installs `vendor` under the repository root (not the caller's directory), exits 0 on success, and leaves the caller's directory restored on return

#### Scenario: Install failure propagates

- **WHEN** `fun install` fails after the binary was verified
- **THEN** bootstrap exits non-zero with the install failure

### Requirement: Bootstrap compatibility VERSION fallback for older fun

If `vendor/fundamental` exists and `VERSION` is absent after successful `fun install`, bootstrap SHALL derive `<ref>\n` only from a pinned `github://owner/repo@<ref>#sha256=<64hex>` explicit non-`latest` ref (1..255 bytes, `^[A-Za-z0-9._+/-]+$`; 40-hex lowercased; valid owner/repo and digest), write atomically beside destination; preserve installer VERSION, no-op non-derivable specs, no stale fallback across pin changes.

#### Scenario: Older fun absent VERSION derives pinned tag

- **WHEN** root manifest pins `fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=57b015ad8d32cbb278677e5fa5373bfb965e861c1db3db00e1e13213228e922a`, released `fun v0.3.4` installs `vendor/fundamental` without `VERSION`, and bootstrap succeeds
- **THEN** bootstrap writes `v0.3.1\n` to `vendor/fundamental/VERSION` via a temporary file in the same directory renamed into place, and the built CLI reports `v0.3.1`

#### Scenario: Installer-authored VERSION is preserved

- **WHEN** `fun install` writes `vendor/fundamental/VERSION` itself (for example `v0.9.0\n`), even if it differs from manifest-derived text
- **THEN** bootstrap leaves that installer-authored `VERSION` byte-identical and does not overwrite it

#### Scenario: Non-derivable manifest specs do not write fallback VERSION

- **WHEN** after install `VERSION` is absent and the manifest fundamental line is absent-ref, `@latest`, non-GitHub, missing `#sha256=`, or has a ref outside the safe allowlist/length
- **THEN** bootstrap exits 0 when install succeeded, writes no `VERSION` file, and built binaries report the existing `unknown` fallback

#### Scenario: Pin change does not retain stale fallback

- **WHEN** older `fun` bootstrap wrote fallback `v0.3.1\n` and the manifest pin is changed to another explicit tag (or non-derivable spec) before bootstrap runs again with a successful tree-replacing install
- **THEN** only the new derived tag (or no `VERSION` for non-derivable) remains and no stale `v0.3.1` fallback persists

### Requirement: Build entry points bootstrap missing vendor

`build-linux-amd64.sh`, `build-windows-amd64.bat`, and `test-windows-amd64.bat` SHALL invoke the platform bootstrap script before compiling or using fundamental when `vendor/fundamental` is absent (or when `test-windows-amd64.bat` also lacks repo-root `fun.exe`), stop with a non-zero exit if bootstrap fails, and only compile/read `vendor/fundamental/VERSION` after the directory exists.

#### Scenario: Linux build script bootstraps missing vendor

- **WHEN** `build-linux-amd64.sh` runs in a checkout without `vendor/fundamental` and bootstrap succeeds
- **THEN** bootstrap runs before compilation, `vendor/fundamental/VERSION` is read for the version define, and `build/fun-linux-amd64` is produced

#### Scenario: Windows build script bootstraps missing vendor

- **WHEN** `build-windows-amd64.bat` runs in a checkout without `vendor\fundamental` and bootstrap succeeds
- **THEN** bootstrap runs before compilation, `vendor\fundamental\VERSION` is read for the version define, and `build\fun-windows-amd64.exe` is produced

#### Scenario: Test entry point bootstraps missing vendor

- **WHEN** `test-windows-amd64.bat` runs in a fresh checkout without `vendor\fundamental` or repo-root `fun.exe`
- **THEN** bootstrap runs first, saves `fun.exe` and installs vendor, and the test sequence proceeds

#### Scenario: Test entry point bootstrap failure stops tests

- **WHEN** bootstrap fails while `test-windows-amd64.bat` is running
- **THEN** the test script exits non-zero without running its test commands

#### Scenario: Bootstrap failure stops build

- **WHEN** bootstrap fails while a build script is running
- **THEN** the build script exits non-zero, does not compile, and does not print a completion message

#### Scenario: Existing vendor skips bootstrap

- **WHEN** `vendor/fundamental` already exists and a build script runs
- **THEN** the build script does not invoke bootstrap and builds using the existing vendor tree

### Requirement: Release workflow bootstraps before version rewrite

The `.github/workflows/release.yml` build job SHALL run matching Linux and Windows bootstrap steps after toolchain checks and before `Set fun.ini version`, SHALL NOT provision a sibling `../fundamental` directory, and SHALL keep Windows save/restore steps around the smoke test preserving both `build/fun-windows-amd64.exe` and tracked `build-windows-amd64.bat`. `.github/scripts/check-release-workflow.sh` SHALL enforce ordering and forbid sibling provisioning.

#### Scenario: Release build bootstraps committed version before rewrite

- **WHEN** a release matrix leg runs the build job
- **THEN** its platform bootstrap step succeeds before `Set fun.ini version` rewrites the version, so bootstrap downloads the released `fun` matching the committed manifest version and installs the pinned dependency before building the new version

#### Scenario: Pull request build bootstraps before build

- **WHEN** a pull request matrix leg runs the build job
- **THEN** its platform bootstrap step runs before the platform build step and vendor is present without any sibling directory copy

#### Scenario: Sibling provisioning is removed

- **WHEN** the release workflow is inspected
- **THEN** it contains no step or command copying `vendor/fundamental` to `../fundamental`

#### Scenario: Windows save and restore preserve binary and tracked script

- **WHEN** the release workflow is inspected
- **THEN** its Windows save step copies both `build/fun-windows-amd64.exe` and `build-windows-amd64.bat` to `$env:RUNNER_TEMP` and its restore step restores both files before smoke/build output upload

#### Scenario: Workflow validator enforces bootstrap ordering

- **WHEN** `check-release-workflow.sh` validates a workflow missing a bootstrap step, moving bootstrap after `Set fun.ini version`, or re-adding sibling provisioning
- **THEN** validation fails

### Requirement: Local fundamental development uses git+file dependency

Local fundamental changes SHALL be consumed by pointing the `fundamental` dependency in a project's `fun.ini` at `git+file://../fundamental@<ref>` (or another valid raw path) and running `fun install`; the repository SHALL NOT provide `vendor-fundamental.sh` or `vendor-fundamental.bat` copy scripts.

#### Scenario: Local git+file dependency installs from sibling repository

- **WHEN** a project manifest sets `fundamental = git+file://../fundamental@<ref>` and `fun install` runs
- **THEN** `vendor/fundamental` is installed from the local git repository, `vendor/fundamental/VERSION` contains the resolved lowercase commit followed by one LF, `.fun-installed` contains the canonical recorded specification `git+file://../fundamental@<ref>`, and the manifest is unchanged

#### Scenario: Sibling copy scripts are absent

- **WHEN** the repository root is inspected
- **THEN** `vendor-fundamental.sh` and `vendor-fundamental.bat` do not exist and documentation directs local development to `git+file://` and the smoke-test local mode
