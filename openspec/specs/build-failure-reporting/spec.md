# build-failure-reporting Specification

## Purpose

Defines the observable failure output of `fun build` when a generated or existing platform build script exits non-zero, ensuring the actual exit code is reported instead of a literal template placeholder.

## Requirements

### Requirement: Build failure reports the actual exit code

When the platform build script exits non-zero, `fun build` SHALL print a failure message with the actual decimal exit code substituted into `Build failed with exit code: <code>` (never the literal placeholder `{code}`) and SHALL exit with that non-zero status.

#### Scenario: Non-zero script exit is reported

- **WHEN** `fun build` executes a build script that exits with status 7
- **THEN** it prints the line `Build failed with exit code: 7` (never literal `{code}`) and exits with status 7

#### Scenario: Non-one non-zero exit status is reported accurately

- **WHEN** the build script exits with status 42
- **THEN** it prints the line `Build failed with exit code: 42` and exits with status 42

#### Scenario: Successful build prints no failure message

- **WHEN** `fun build` runs and the build script exits 0
- **THEN** `fun build` exits 0 and prints no build failure message
