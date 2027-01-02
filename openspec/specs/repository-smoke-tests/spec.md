# repository-smoke-tests Specification

## Purpose

Defines the repository's platform smoke tests: a fresh `fun init` path that uses the real downloaded vendor tree and a local-fundamental mode that installs the sibling fundamental repository through a `git+file://` manifest override.

## Requirements

### Requirement: Smoke tests use the real fun init vendor download

`smoke-test-linux-amd64.sh` and `smoke-test-windows-amd64.bat` SHALL build the CLI, run `fun init` in a clean smoke directory, verify scaffolded files and `.fun-installed`/`VERSION` from the real download without copying any repository or sibling vendor tree, verify the scaffolded platform build script runs, run `fun build`, and execute the produced app.

#### Scenario: Linux fresh-init smoke leg

- **WHEN** `smoke-test-linux-amd64.sh` runs with `FUN_SMOKE_LOCAL_FUNDAMENTAL` unset
- **THEN** it builds the CLI with `./build-linux-amd64.sh`, `fun init` downloads fundamental into `vendor/fundamental` with matching `.fun-installed` and `VERSION` (`<resolved tag>\n`), no manual vendor copy runs, `build-linux-amd64.sh` is executable and succeeds, `fun build` succeeds, and `build/my-project-linux-amd64` runs successfully

#### Scenario: Windows fresh-init smoke leg

- **WHEN** `smoke-test-windows-amd64.bat` runs with `FUN_SMOKE_LOCAL_FUNDAMENTAL` unset
- **THEN** it builds the CLI by running repo-root `fun.exe build` (bootstrapping the released `fun` if missing) while backing up and restoring tracked `build-windows-amd64.bat` around that root build (including on build failure), copies the built binary to the smoke directory, `fun init` downloads fundamental into `vendor/fundamental` with matching `.fun-installed` and `VERSION` (`<resolved tag>\n`), no `../fundamental` copy runs, scaffold `build-windows-amd64.bat` succeeds, `fun build` succeeds, and `build/my-project-windows-amd64.exe` runs successfully

#### Scenario: Fresh-init smoke fails when scaffold script cannot build or is not executable

- **WHEN** the scaffolded build script omits required sources or otherwise fails to compile, or the POSIX scaffold script is not executable
- **THEN** the fresh-init smoke leg fails (fail-fast stop-on-first-failure behavior is additionally verified by the scaffold negative tests)

### Requirement: Smoke tests support local-fundamental mode

When `FUN_SMOKE_LOCAL_FUNDAMENTAL` is non-empty, smoke tests SHALL replace the scaffolded manifest's fundamental line with `fundamental = git+file://../fundamental@<ref>` (variable as `<ref>`), run `fun install`, verify `vendor/fundamental/VERSION` equals the lowercase commit resolved from sibling `../fundamental` followed by one LF and `.fun-installed` equals the canonical manifest line bytes, then build and run the app without manual vendor copies.

#### Scenario: Linux local-fundamental mode

- **WHEN** `smoke-test-linux-amd64.sh` runs with `FUN_SMOKE_LOCAL_FUNDAMENTAL=<ref>` and sibling `../fundamental` resolves `<ref>` to a commit compatible with the CLI sources
- **THEN** the scaffolded `fun.ini` carries `fundamental = git+file://../fundamental@<ref>`, `fun install` installs from `../fundamental`, `vendor/fundamental/VERSION` contains exactly the lowercase resolved commit followed by one LF, `.fun-installed` equals `git+file://../fundamental@<ref>`, and `fun build` plus the produced application succeed

#### Scenario: Windows local-fundamental mode

- **WHEN** `smoke-test-windows-amd64.bat` runs with `FUN_SMOKE_LOCAL_FUNDAMENTAL=<ref>` and sibling `..\fundamental` resolves `<ref>` to a commit compatible with the CLI sources
- **THEN** the scaffolded `fun.ini` carries `fundamental = git+file://../fundamental@<ref>`, `fun install` installs from `..\fundamental`, `vendor\fundamental\VERSION` contains exactly the lowercase resolved commit followed by one LF, `.fun-installed` equals `git+file://../fundamental@<ref>`, and `fun build` plus the produced application succeed

#### Scenario: Default mode does not run local override

- **WHEN** `FUN_SMOKE_LOCAL_FUNDAMENTAL` is unset or empty
- **THEN** smoke tests keep the `fun init` GitHub-pinned fundamental line and do not run the local `git+file://` install
