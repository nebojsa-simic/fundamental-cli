# Spec Delta

## MODIFIED Requirements

### Requirement: Fundamental is verified before manifest write

`fun init` SHALL install fundamental via the GitHub release-archive transport, write the pinned marker, render the flat manifest, then write the Config-resolved manifest. Pre-write failures (unresolved Config path, install, marker, render) SHALL report on stderr, create no manifest when absent, leave an existing manifest byte-identical, and exit 1. A write failure SHALL report `Error: failed to write fun.ini`, suppress success output, and exit 1 without a byte-identity guarantee.

#### Scenario: Init installs fundamental and writes matching marker

- **WHEN** `fun init` succeeds
- **THEN** the production `vendor/fundamental` contains the extracted `arch/`, `include/`, and `src/` subtrees from the release archive plus `vendor/fundamental/.fun-installed` and `vendor/fundamental/VERSION` containing the resolved tag followed by LF, the marker equals the manifest's pinned fundamental specification bytes, stdout contains `Installed fundamental <tag>` before the completion banner and `Next steps:` block, and exit status is 0

#### Scenario: Fundamental install failure writes no manifest

- **WHEN** the GitHub release lookup, download, digest verification, archive extraction, or swap fails during `fun init`
- **THEN** stderr reports `Error: fundamental: <reason>`, no manifest is created when absent, any existing manifest at the Config-resolved path is byte-identical, stdout contains no `Installed fundamental`, no `Project initialized successfully!` banner, and no `Next steps:` block, and exit status is 1

#### Scenario: Marker failure prevents manifest write

- **WHEN** fundamental installs but writing the marker fails during `fun init`
- **THEN** stderr reports the marker failure, no manifest is written, any existing manifest is byte-identical, stdout contains no success/completion banner, and exit status is 1

#### Scenario: Manifest render failure preserves existing manifest

- **WHEN** fundamental installs and its marker is written but manifest rendering fails validation during `fun init`
- **THEN** stderr reports the error, no manifest is written, any existing manifest is byte-identical, stdout contains no success/completion banner, and exit status is 1

#### Scenario: Manifest write failure reports error and suppresses success

- **WHEN** fundamental installs, its marker is written, rendering succeeds, but writing the manifest at the Config-resolved path fails
- **THEN** stderr reports `Error: failed to write fun.ini`, stdout contains no `Installed fundamental`, `Project initialized successfully!` banner, or `Next steps:` block, no success state is reported, exit status is 1, and no byte-identity is guaranteed once the in-place write has begun

#### Scenario: Existing legacy manifest is replaced only on success

- **WHEN** `fun init` runs with an existing sectioned legacy `fun.ini` at the Config-resolved path and succeeds
- **THEN** the legacy manifest is replaced by the flat pinned manifest with no section headers and no legacy `local` dependency value

#### Scenario: Initialized fundamental updates like any GitHub dependency

- **WHEN** a project initialized by `fun init` later runs no-argument `fun update` with a newer fundamental release available
- **THEN** the fundamental dependency is advanced and re-pinned by the same GitHub update path as any other GitHub dependency

## ADDED Requirements

### Requirement: Scaffolded build scripts are complete and executable

`fun init` SHALL scaffold `build-windows-amd64.bat` and `build-linux-amd64.sh` as complete fail-fast build scripts for the scaffolded project: they SHALL compile all scaffold sources with the required installed fundamental modules and version defines, output `build/my-project-windows-amd64.exe` or `build/my-project-linux-amd64` matching manifest `name = my-project`, and the Linux script SHALL be executable (`test -x`) on POSIX.

#### Scenario: Linux scaffold script builds the project directly

- **WHEN** `fun init` succeeds on Linux and `./build-linux-amd64.sh` runs before any `fun build` regeneration
- **THEN** the script is executable (`test -x`), contains `set -e` before build commands, compiles all scaffold and required fundamental sources, and produces a runnable `build/my-project-linux-amd64`

#### Scenario: Windows scaffold script builds the project directly

- **WHEN** `fun init` succeeds on Windows and `build-windows-amd64.bat` runs before any `fun build` regeneration
- **THEN** the script compiles all scaffold and required fundamental sources with per-command error checks and produces a runnable `build/my-project-windows-amd64.exe`

#### Scenario: Init success prints scaffold output paths

- **WHEN** `fun init` succeeds
- **THEN** stdout Next steps prints `.\build\my-project-windows-amd64.exe` and `./build/my-project-linux-amd64` as the run paths

#### Scenario: Scaffold scripts sanitize unsafe version values

- **WHEN** `fun.ini` `version` or `vendor/fundamental/VERSION` first line is `x"&whoami>pwn.txt&` and a scaffolded script runs
- **THEN** affected define uses `unknown`, no embedded command executes and no `pwn.txt` is created on Windows or Linux, and safe tags/commits build with their values; the `VERSION` file bytes remain verbatim

#### Scenario: POSIX executable-bit spawn failure aborts init before install

- **WHEN** spawning the `chmod` process to mark `build-linux-amd64.sh` executable fails during `fun init`
- **THEN** stderr reports a clear executable-bit error, exit status is 1, no fundamental installer runs, no manifest is created when absent and any existing manifest is byte-identical, stdout has no success banner or `Next steps:` block, and no vendor tree is created

#### Scenario: POSIX executable-bit non-zero exit aborts init before install

- **WHEN** `chmod` completes with a non-zero exit code (for example 7) while marking `build-linux-amd64.sh` executable during `fun init`
- **THEN** stderr reports a clear executable-bit error, exit status is 1, no fundamental installer runs, no manifest is created when absent and any existing manifest is byte-identical, stdout has no success banner or `Next steps:` block, no vendor tree is created, and the spawned process handle/state is cleaned up

#### Scenario: Linux scaffold script stops on first failure

- **WHEN** a scaffold source has a compile error and `./build-linux-amd64.sh` runs
- **THEN** the script exits non-zero without printing `Build complete`

#### Scenario: Windows scaffold script stops on first failure

- **WHEN** a scaffold source has a compile error and `build-windows-amd64.bat` runs
- **THEN** the script exits with a non-zero errorlevel without printing `Build complete`
