# project-initialization Specification

## Purpose

Defines the dependency-related behavior of `fun init`: generating the flat initial `fun.ini` with fundamental pinned as a GitHub dependency, installing and verifying fundamental before writing that manifest, and reporting initialization failures.

## ADDED Requirements

### Requirement: Flat pinned initial manifest output
`fun init` SHALL render the initial `fun.ini` as a flat manifest using the manifest renderer with no section headers and LF line endings. It SHALL contain the eight project settings in documented order and exactly one dependency line `fundamental = github://nebojsa-simic/fundamental@<resolved tag>#sha256=<archive digest>` with a lowercase digest; the configured `cpu` option SHALL be rendered and default to `avx512`. Invalid CPU SHALL report the existing error, write no manifest, and exit 1.

#### Scenario: Successful init writes flat pinned manifest
- **WHEN** `fun init` succeeds with installed fundamental release tag `v0.3.1` and archive digest `<digest>`
- **THEN** `fun.ini` contains the eight `key = value` setting lines in order, a blank line, `; dependencies`, and `fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=<digest>` with LF endings and no section headers

#### Scenario: Configured CPU is rendered in manifest
- **WHEN** `fun init` runs with a valid configured `cpu` value such as `avx2`
- **THEN** the rendered manifest contains `cpu = avx2` and the project still initializes successfully

#### Scenario: Invalid CPU option creates no manifest
- **WHEN** `fun init` is invoked with an invalid `--config:cpu` value
- **THEN** stderr reports the existing invalid CPU error, no manifest is written, fundamental is not installed, and exit status is 1

### Requirement: Config-resolved manifest write path
`fun init` SHALL write the rendered manifest to the exact Config-resolved manifest path (`{exe_dir}/fun.ini`) used by dependency commands and the manifest module, not a cwd-relative path. Scaffold files and the `vendor` root remain relative to the current working directory. If Config cannot resolve a manifest path, init SHALL report `Error: cannot resolve fun.ini path`, exit 1, install nothing, and write no manifest.

#### Scenario: Manifest is written next to the executable, not the current directory
- **WHEN** `fun init`'s dependency stage succeeds while the executable directory and the current working directory differ
- **THEN** the manifest is written at `{exe_dir}/fun.ini`, no manifest is written in the other directory, and scaffold files remain in the current directory

#### Scenario: Unresolved manifest path fails before install
- **WHEN** Config cannot capture the manifest path
- **THEN** stderr reports `Error: cannot resolve fun.ini path`, no fundamental install runs, no manifest is written, and exit status is 1

### Requirement: Install-before-write and later update
`fun init` SHALL install fundamental via the GitHub release-archive transport, write its marker, render the manifest, then write it at the Config-resolved path. Pre-write failures leave an existing manifest byte-identical or absent; legacy sectioned manifests are replaced only on success. Write failure reports `Error: failed to write fun.ini`, exits 1, and has no byte-identity guarantee. The initialized fundamental line advances under no-argument `fun update` as a GitHub dependency.

#### Scenario: Init installs fundamental and writes matching marker
- **WHEN** `fun init` succeeds
- **THEN** `vendor/fundamental` contains only the extracted `arch/`, `include/`, and `src/` subtrees plus `vendor/fundamental/.fun-installed`, the marker equals the manifest's pinned fundamental specification bytes, and exit status is 0

#### Scenario: Fundamental install failure writes no manifest
- **WHEN** release lookup, download, digest verification, extraction, or swap fails during `fun init`
- **THEN** stderr reports `Error: fundamental: <reason>`, no manifest is created when absent, any existing manifest at the Config-resolved path is byte-identical, and exit status is 1

#### Scenario: Existing legacy manifest replaced only on success
- **WHEN** `fun init` runs with an existing sectioned legacy `fun.ini` at the Config-resolved path and succeeds
- **THEN** the legacy manifest is replaced by the flat pinned manifest with no section headers and no legacy bare or shorthand dependency value

#### Scenario: Manifest write failure reports error
- **WHEN** fundamental installs, its marker is written, rendering succeeds, but writing the manifest at the Config-resolved path fails
- **THEN** stderr reports `Error: failed to write fun.ini`, stdout contains no success banner, exit status is 1, and no byte-identity guarantee applies once the in-place write has begun

#### Scenario: Initialized fundamental updates like any GitHub dependency
- **WHEN** a project initialized by `fun init` later runs no-argument `fun update` with a newer fundamental release available
- **THEN** the fundamental dependency is advanced and re-pinned by the same GitHub update path as any other GitHub dependency
