# dependency-update Specification

## Purpose

Defines the two forms of `fun update`: no-argument advancement of GitHub dependencies to their newest release with refreshed digests, and named re-pinning of one GitHub or git dependency to a requested reference after verification.

## ADDED Requirements

### Requirement: No-argument update advancement
With no arguments, `fun update` SHALL validate the manifest and process dependencies in order. For each GitHub dependency it SHALL verify and install the newest release without carrying the old reference or digest, write its pinned marker, and update only that line when canonical bytes differ. Git and file dependencies SHALL be skipped. Failures SHALL report `Error: <name>: <reason>`, continue, and exit 1 if any failed.

#### Scenario: Freshly initialized fundamental advances on update
- **WHEN** a project initialized with fundamental pinned to `@v0.3.1#sha256=<old>` runs no-argument `fun update` and the newest release is `v0.4.0` with digest `<new>`
- **THEN** the fundamental line becomes `github://nebojsa-simic/fundamental@v0.4.0#sha256=<new>`, `vendor/fundamental` holds the new release, its marker matches the new pinned bytes, and all other manifest bytes are unchanged

#### Scenario: Only advanced GitHub lines change
- **WHEN** a manifest has two GitHub dependencies and settings or comments around them and both resolve to newer releases
- **THEN** only those two dependency values change, preserving settings, comments, blank lines, line endings, and ordering

#### Scenario: Wrong digest is repaired by update
- **WHEN** a GitHub dependency line records a mismatched digest and no-argument `fun update` succeeds against the newest release
- **THEN** the dependency is reinstalled without verifying the stale digest and the manifest line and marker receive the fresh tag and computed digest

#### Scenario: Git and file dependencies skipped
- **WHEN** the manifest contains a git dependency pinned to a commit and a file dependency and no-argument `fun update` runs
- **THEN** no installer runs for them, their manifest lines and vendor directories are unchanged, and stdout reports `Skipped <name> (git)` and `Skipped <name> (file)`

#### Scenario: Unchanged GitHub dependency writes no manifest change
- **WHEN** the newest release tag and archive digest equal the manifest's existing canonical pinned specification
- **THEN** the marker is refreshed to the pinned bytes, `fun.ini` remains byte-identical, and stdout reports `Up-to-date <name>`

#### Scenario: One failed GitHub update does not stop others
- **WHEN** the first of two GitHub dependencies fails download or verification and the second succeeds
- **THEN** stderr reports `Error: <name>: <reason>` for the failed dependency, its manifest line and old vendor copy remain intact, the second is updated and marked, and exit status is 1

### Requirement: Named re-pin of one dependency
`fun update <name> <reference>` SHALL require exactly two operands and validate the manifest, dependency name, target, and reference before installing. A reference containing `#` SHALL be rejected before candidate parsing. For GitHub or git it SHALL build a candidate from the recorded source and `@<reference>`, parse it, verify and install it, write the pinned marker, then update that manifest line; file dependencies SHALL be rejected as not re-pinnable.

#### Scenario: Named GitHub update re-pins tag and digest
- **WHEN** `fun update mylib v1.2.3` targets a GitHub dependency and verification resolves tag `v1.2.3` with digest `<digest>`
- **THEN** the manifest line becomes `<source>@v1.2.3#sha256=<digest>`, the marker matches those bytes, stdout reports `Updated mylib = <pinned spec>`, and exit status is 0

#### Scenario: Named GitHub update accepts latest and commit references
- **WHEN** `fun update mylib latest` or a 40-hex commit reference is supplied for a GitHub dependency
- **THEN** the line is pinned to the resolved latest tag with digest or to the lowercase commit reference with digest respectively

#### Scenario: Named git update re-pins commit without digest
- **WHEN** `fun update lib main` targets a git dependency verified at commit `4c1f9ab0e2...`
- **THEN** the manifest line becomes `<source>@4c1f9ab0e2...` with no digest, the marker matches, and stdout reports the updated pinned line

#### Scenario: File dependency cannot be re-pinned
- **WHEN** `fun update shared v1` targets a file dependency
- **THEN** stderr reports that the file dependency cannot be re-pinned, no installer runs, the manifest and vendor directory are unchanged, and exit status is 1

#### Scenario: Reference containing digest separator rejected
- **WHEN** the supplied reference contains `#`, such as `v1#sha256=<64 hex>`
- **THEN** stderr reports an invalid dependency specification or reference error before candidate parsing or installation, no installer runs, and the manifest is unchanged

#### Scenario: Invalid reference rejected before installing
- **WHEN** the supplied reference is empty, fails reference validation, exceeds 255 bytes, or is `latest` on a git source
- **THEN** stderr reports the specification error, no installer runs, the manifest is unchanged, and exit status is 1
