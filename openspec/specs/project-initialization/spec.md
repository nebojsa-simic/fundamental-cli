# project-initialization Specification

## Purpose

Defines the dependency-related behavior of `fun init`: generating the flat initial `fun.ini` with fundamental pinned as a GitHub dependency, installing and verifying fundamental before writing that manifest, and reporting initialization failures.

## Requirements

### Requirement: Flat pinned initial manifest

`fun init` SHALL render the initial `fun.ini` as a flat manifest using the manifest renderer, with no section headers and LF line endings. It SHALL contain the eight project settings in documented order and exactly one dependency line: `fundamental = github://nebojsa-simic/fundamental@<resolved tag>#sha256=<archive digest>` with a lowercase digest. The settings SHALL preserve the scaffolded project defaults, with `cpu` taken from the existing configuration option and defaulting to `avx512`.

#### Scenario: Successful init writes flat pinned manifest

- **WHEN** `fun init` succeeds with installed fundamental release tag `v0.3.1` and archive digest `<digest>`
- **THEN** `fun.ini` contains the eight `key = value` setting lines in order, a blank line, `; dependencies`, and `fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=<digest>` with LF endings and no section headers

#### Scenario: Configured CPU is rendered in manifest

- **WHEN** `fun init` runs with a valid configured `cpu` value such as `avx2`
- **THEN** the rendered manifest contains `cpu = avx2` and the project still initializes successfully

#### Scenario: Invalid CPU option creates no manifest

- **WHEN** `fun init` is invoked with an invalid `--config:cpu` value
- **THEN** stderr reports the existing invalid CPU error, no manifest is written, fundamental is not installed, and exit status is 1

### Requirement: Manifest write path uses Config-resolved location

`fun init` SHALL write the rendered manifest to the exact Config-resolved manifest path (`{exe_dir}/fun.ini`) used by dependency commands and the manifest module, not a cwd-relative path. Scaffold files and the `vendor` root remain relative to the current working directory. If Config cannot resolve a manifest path, init SHALL report an error, exit 1, install nothing, and write no manifest.

#### Scenario: Manifest is written next to the executable, not the current directory

- **WHEN** `fun init`'s dependency stage succeeds while the executable directory and the current working directory differ
- **THEN** the manifest is written at `{exe_dir}/fun.ini`, no manifest is written in the other directory, and scaffold files remain in the current directory

#### Scenario: Unresolved manifest path fails before install

- **WHEN** Config cannot capture the manifest path because the executable directory or app name path is unresolvable under portable limits
- **THEN** stderr reports `Error: cannot resolve fun.ini path`, no fundamental install runs, no manifest is written, and exit status is 1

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
