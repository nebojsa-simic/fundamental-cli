# dependency-update Specification

## Purpose

Defines the two forms of `fun update`: no-argument advancement of GitHub dependencies to their newest release with refreshed digests, and named re-pinning of one GitHub or git dependency to a requested reference after verification.

## ADDED Requirements

### Requirement: No-argument update advances GitHub dependencies

With no arguments, `fun update` SHALL validate the manifest and process dependency entries in manifest order. For each GitHub dependency it SHALL verify and install the newest release for the recorded source without carrying the old reference or digest, build the pinned specification with the resolved tag and archive digest, write the marker, and update only that manifest line when its canonical bytes differ. Git and file dependencies SHALL be skipped without installation or manifest changes.

#### Scenario: Freshly initialized fundamental advances on update

- **WHEN** a project initialized with fundamental pinned to `@v0.3.1#sha256=<old>` runs no-argument `fun update` and the newest release is `v0.4.0` with digest `<new>`
- **THEN** the fundamental line becomes `github://nebojsa-simic/fundamental@v0.4.0#sha256=<new>`, `vendor/fundamental` holds the new release, its marker matches the new pinned bytes, and all other manifest bytes are unchanged

#### Scenario: Only advanced GitHub lines change

- **WHEN** a manifest has two GitHub dependencies and settings/comments around them and both resolve to newer releases
- **THEN** only those two dependency values change, preserving settings, comments, blank lines, line endings, and ordering

#### Scenario: Wrong digest is repaired by update

- **WHEN** a GitHub dependency line records a mismatched digest and no-argument `fun update` succeeds against the newest release
- **THEN** the dependency is reinstalled without verifying the stale digest and the manifest line and marker receive the fresh tag and computed digest

#### Scenario: Git dependency stays pinned

- **WHEN** the manifest contains a git dependency pinned to a commit and no-argument `fun update` runs
- **THEN** no installer runs for that dependency, its manifest line is byte-identical, its vendor directory and marker are unchanged, and stdout reports `Skipped <name> (git)`

#### Scenario: File dependency is skipped

- **WHEN** the manifest contains a file dependency and no-argument `fun update` runs
- **THEN** no installer runs for that dependency, its manifest line and vendor directory are unchanged, and stdout reports `Skipped <name> (file)`

#### Scenario: Unchanged GitHub dependency writes no manifest change

- **WHEN** the newest release tag and archive digest equal the manifest's existing canonical pinned specification
- **THEN** the marker is refreshed to the pinned bytes, `fun.ini` remains byte-identical, and stdout reports `Up-to-date <name>`

#### Scenario: Successful advancement prints updated line

- **WHEN** a GitHub dependency is advanced and its manifest line changes
- **THEN** stdout reports `Updated <name> = <pinned spec>` for that dependency

### Requirement: No-argument update aggregates failures

No-argument update SHALL report each failed GitHub dependency as `Error: <name>: <reason>` on stderr, continue processing remaining dependencies in manifest order, and exit 1 if any failed and 0 otherwise. Verification or installation failures SHALL preserve the dependency's manifest line, vendor copy, and marker. Post-install marker or manifest-edit failures SHALL NOT roll back the verified install and follow marker/manifest contracts.

#### Scenario: One failed GitHub update does not stop others

- **WHEN** the first of two GitHub dependencies fails download or verification and the second succeeds
- **THEN** stderr reports `Error: <name>: <reason>` for the failed dependency, its manifest line and old vendor copy remain intact, the second is updated and marked, and exit status is 1

#### Scenario: Failed update preserves manifest line and old install

- **WHEN** GitHub verification or installation fails for a dependency with an existing installed directory
- **THEN** its manifest line is unchanged, the old vendor directory and marker are intact, and exit status is 1

#### Scenario: Marker failure after install leaves verified tree

- **WHEN** a GitHub dependency installs successfully but writing its `.fun-installed` marker fails
- **THEN** stderr reports the failure for that dependency, its manifest edit is skipped so the manifest line remains unchanged, the newly verified vendor tree is present and not rolled back with a stale, absent, or unusable marker, remaining dependencies are still attempted, exit status is 1, and a later install or update repairs the state

#### Scenario: Manifest edit failure after install follows manifest contract

- **WHEN** a GitHub dependency installs and its marker is written but the final manifest update fails
- **THEN** stderr reports the manifest diagnostic, remaining dependencies are still attempted, and exit status is 1; a pre-replacement failure leaves the old manifest line byte-identical while a post-replacement write error may leave the complete updated line on disk, and the verified vendor tree and marker are not rolled back

#### Scenario: Invalid manifest or empty dependency list

- **WHEN** no-argument `fun update` runs with an invalid manifest or a valid manifest containing no dependencies
- **THEN** an invalid manifest prints the line-numbered diagnostic and exits 1 without installing, while an empty dependency list prints nothing and exits 0

### Requirement: Named update re-pins one dependency

`fun update <name> <reference>` SHALL require exactly two operands and validate the manifest, dependency name, target, and reference before installing. References containing `#` SHALL be rejected before candidate parsing. For GitHub or git it SHALL build a candidate from the recorded source and `@<reference>`, validate it via the shared parser, verify/install, write the pinned marker, then update that manifest line. File dependencies SHALL be rejected as not re-pinnable.

#### Scenario: Wrong argument count reports update usage

- **WHEN** `fun update` receives one operand or more than two operands, such as `fun update onlyname` or `fun update a b c`
- **THEN** stderr receives `Error: usage: fun update [<name> <reference>]`, stdout is empty, the manifest and vendor directory are unchanged, and exit status is 1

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
- **THEN** stderr reports `Error: cannot re-pin file dependency 'shared'`, no installer runs, the manifest and vendor directory are unchanged, and exit status is 1

#### Scenario: Reference containing digest separator rejected

- **WHEN** the supplied reference contains `#`, such as `v1#sha256=<64 hex>`
- **THEN** stderr reports an invalid dependency specification/reference error before candidate parsing or installation, no installer runs, the manifest is unchanged, and exit status is 1

#### Scenario: Invalid reference rejected before installing

- **WHEN** the supplied reference is empty, fails reference validation, exceeds 255 bytes, or is `latest` on a git source
- **THEN** stderr reports the specification error, no installer runs, the manifest is unchanged, and exit status is 1

#### Scenario: Missing or non-dependency target rejected before installing

- **WHEN** the requested name matches no dependency, matches a setting, is invalid, or the manifest is invalid
- **THEN** stderr reports the error or line-numbered diagnostic, no installer runs, the manifest is unchanged, and exit status is 1

#### Scenario: Named update failure state

- **WHEN** named update fails during verification, marker writing, or the final manifest update
- **THEN** verification failure preserves the old vendor copy, marker, and manifest line; marker failure leaves the manifest line byte-identical with the new verified tree and a stale/absent marker; a pre-replacement manifest failure leaves the manifest byte-identical while a post-replacement write error may leave the complete updated line; no rollback undoes a verified tree, and exit status is 1
