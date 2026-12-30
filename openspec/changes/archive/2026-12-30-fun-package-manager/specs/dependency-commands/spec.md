# dependency-commands Specification

## Purpose

Defines the CLI dependency commands `add`, `install`, `remove`, and `list`: argument handling, verification and pinning order, exact output and exit behavior, failure aggregation, and invariants that protect the manifest from unverified entries.

## ADDED Requirements

### Requirement: Dependency command surface and exit status
The CLI SHALL register `add`, `install`, `remove`, `list`, and `update`. Success SHALL exit 0; usage errors, invalid specifications or names, manifest errors, install failures, marker failures, and removal failures SHALL exit 1. Normal results SHALL go to stdout and errors and warnings to stderr. Commands SHALL reject wrong argument counts with the exact usage line on stderr and exit 1 without reading or changing files.

#### Scenario: Dependency commands are registered
- **WHEN** `fun add`, `fun install`, `fun remove`, `fun list`, or `fun update` is invoked
- **THEN** the command is dispatched to its implementation rather than reported as an unknown command

#### Scenario: Wrong argument count rejects with usage error
- **WHEN** `fun add` has no specification, `fun install` or `fun list` has an extra argument, `fun remove` has no name or too many arguments, or `fun update` receives one operand or more than two operands
- **THEN** stderr receives the exact usage line, stdout is empty, files are unchanged, and the exit status is 1

#### Scenario: Manifest diagnostic goes to stderr with line numbers
- **WHEN** a dependency command reads a manifest containing an invalid dependency line on line 4
- **THEN** stderr receives the `fun.ini:4: ...` diagnostic, stdout is empty for `list`, and the exit status is 1

### Requirement: Pinned specification recording forms
After successful verification a command SHALL build a canonical pinned specification: GitHub uses the full source with `@<resolved tag>` (or the lowercase 40-hex commit reference) plus `#sha256=<lowercase archive digest>`; git uses the full source with `@<lowercase 40-hex resolved commit>` and no digest; file uses the canonical rendering of the input specification unchanged. The result SHALL fit manifest value limits.

#### Scenario: GitHub latest or tag pins tag and archive digest
- **WHEN** a GitHub specification with no reference, `@latest`, or an explicit tag is verified and resolves to tag `v0.3.1` with archive digest `9f2c...`
- **THEN** the pinned specification is `<source>@v0.3.1#sha256=9f2c...` in lowercase canonical form

#### Scenario: GitHub commit reference pins lowercase commit and digest
- **WHEN** `github://owner/repo@CF640C350E5692DDD0B244B204B7D1D5FF850ED1` is verified
- **THEN** the pinned specification uses the lowercase 40-hex commit as reference and appends `#sha256=<archive digest>`

#### Scenario: Git reference pins resolved commit without digest
- **WHEN** `https://host/user/lib.git@main#sha256=0000000000000000000000000000000000000000000000000000000000000000` is verified and resolves to commit `4c1f9ab0e2...`
- **THEN** the pinned specification is `https://host/user/lib.git@4c1f9ab0e2...` with the supplied digest removed

#### Scenario: File specification stays unpinned
- **WHEN** `file://../shared` or `file://../shared#sha256=<valid hex>` is added
- **THEN** the recorded specification is the canonical rendering of the input with no reference added

### Requirement: Add verifies before recording
`fun add <spec>` SHALL parse the specification, derive the default name, and run manifest, name, setting, duplicate, specification, and target preflight validation before any installer runs. Only after verification and installation succeed SHALL it write the marker and append one pinned manifest line, printing `Added <name> = <pinned spec>` on success.

#### Scenario: Add file dependency records one line and installs
- **WHEN** a valid project manifest and `fun add file://../shared` are supplied with a readable source tree
- **THEN** `vendor/shared` contains the copied tree, `vendor/shared/.fun-installed` holds `file://../shared`, exactly one `shared = file://../shared` line is appended, stdout is `Added shared = file://../shared`, and exit status is 0

#### Scenario: Add GitHub or git dependency records pinned identity
- **WHEN** `fun add github://owner/repo@latest` or `fun add https://host/org/lib.git@main` verifies successfully
- **THEN** the appended line is the canonical pinned specification form, the marker contains those exact bytes, and stdout reports the pinned line

#### Scenario: Add preflights before installing
- **WHEN** `fun add` is given an invalid or underivable specification, an invalid or duplicate or setting-colliding name, a missing manifest, or an invalid manifest
- **THEN** the installer is not invoked, `vendor/` is unchanged, the manifest is byte-identical, stderr reports the preflight error, and exit status is 1

### Requirement: Add failure and manifest edit contract
Preflight, verification, installation, marker, and pre-replacement manifest-edit failures SHALL leave the manifest byte-identical. A marker failure after installation SHALL preserve the verified vendor tree without a usable marker; a post-replacement manifest write error may leave the complete appended line on disk without rollback of the verified vendor tree or marker, reporting an error and exit 1.

#### Scenario: Add install failure leaves manifest unchanged
- **WHEN** the installer fails verification, for example a digest mismatch, unavailable reference, or missing source
- **THEN** stderr receives `Error: <name>: <reason>`, no manifest line or marker is written, any previous installed tree is preserved, and exit status is 1

#### Scenario: Add marker write failure fails cleanly
- **WHEN** installation succeeds but writing the marker fails
- **THEN** stderr reports `Error: <name>: <marker message>`, the manifest remains byte-identical, the verified vendor tree is present without a usable marker, and exit status is 1

#### Scenario: Add manifest append failure follows manifest contract
- **WHEN** installation and marker writing succeed but the final manifest append fails
- **THEN** stderr reports the failure and exit status is 1; a pre-replacement failure leaves the manifest byte-identical, while a post-replacement write error may leave the complete appended line on disk, and the verified vendor tree and marker are not rolled back

### Requirement: Install processes recorded specifications
`fun install` SHALL take no arguments, validate the manifest, and install exactly the recorded dependencies in manifest order without changing `fun.ini` or resolving new pins. For each success it SHALL write the marker with the canonical manifest specification and print `Installed <name>`. It SHALL continue after dependency failures, report each as `Error: <name>: <reason>`, and exit 0 only when every dependency succeeds.

#### Scenario: Install processes every manifest dependency
- **WHEN** a manifest records one GitHub, one git, and one file dependency and `fun install` runs successfully
- **THEN** all three vendor directories are installed, each marker contains the canonical manifest specification, stdout has one `Installed <name>` line per dependency in manifest order, `fun.ini` is byte-identical, and exit status is 0

#### Scenario: Install does not rewrite recorded lines
- **WHEN** the manifest records a GitHub dependency with `@latest` or an unpinned git reference and `fun install` succeeds
- **THEN** the manifest line remains exactly as recorded and the marker stores the canonical recorded specification

#### Scenario: Two broken dependencies are both reported
- **WHEN** the manifest contains two dependencies whose installations fail and one whose installation succeeds
- **THEN** stderr contains one `Error: <name>: <reason>` line for each failure, stdout contains `Installed <name>` for the success, all were attempted, and exit status is 1

#### Scenario: Install with no dependencies succeeds silently
- **WHEN** the manifest is valid and contains no dependency entries
- **THEN** stdout and stderr are empty and exit status is 0

### Requirement: Remove deletes line and vendor directory
`fun remove <name>` SHALL validate the manifest and requested name, delete the dependency line through the manifest writer when present (warning without failing when absent), and remove `vendor/<name>` only when it is a real directory without following links (warning without failing when absent or non-directory). Setting names and invalid names SHALL exit 1. Success prints `Removed <name>` when a dependency line was removed; manifest line removal failure SHALL abort before vendor deletion.

#### Scenario: Remove existing dependency deletes line and directory
- **WHEN** manifest dependency `shared` and real directory `vendor/shared` exist and `fun remove shared` runs
- **THEN** the manifest line is deleted with other bytes unchanged, `vendor/shared` is removed, stdout is `Removed shared`, and exit status is 0

#### Scenario: Missing line warns without failing
- **WHEN** the manifest has no dependency named `ghost` and `vendor/ghost` does not exist
- **THEN** stderr contains warnings that the dependency line and vendor directory are absent, stdout is empty, the manifest is byte-identical, and exit status is 0

#### Scenario: Remove does not follow linked vendor entry
- **WHEN** `vendor/shared` is a symbolic link, junction, or regular file
- **THEN** the entry and its link target are left unchanged, stderr warns that it is not a directory, the manifest line is still deleted if present, and exit status is 0

#### Scenario: Remove rejects invalid manifest before changes
- **WHEN** the manifest is invalid and `fun remove shared` runs
- **THEN** stderr receives the line-numbered diagnostic, neither manifest nor vendor directory changes, and exit status is 1

### Requirement: List reports dependency state
`fun list` SHALL validate the manifest and print one tab-separated stdout row `<name>\t<kind>\t<identity>\t<state>` per dependency in manifest order, where kind is `github`, `git`, or `file`, identity is the canonical `@<ref>` and/or `#sha256=<digest>` suffix or `-`, and state is `installed`, `missing`, or `mismatch`. Warnings go to stderr; a valid manifest exits 0 and an invalid manifest exits 1 with no rows.

#### Scenario: List prints rows for all source kinds
- **WHEN** the manifest records a pinned GitHub dependency, a git dependency pinned to a commit, and a file dependency with matching markers
- **THEN** stdout has three tab-separated rows in manifest order with kinds `github`, `git`, and `file`, identities `@v0.3.1#sha256=<digest>`, `@<commit>`, and `-`, state `installed`, and exit status is 0

#### Scenario: Missing vendor directory flags missing
- **WHEN** a listed dependency has no real `vendor/<name>` directory
- **THEN** its stdout row has state `missing`, stderr contains a warning naming the missing directory, and exit status is 0

#### Scenario: Marker mismatch flags mismatch
- **WHEN** a listed dependency has a real vendor directory whose marker is absent or differs from the canonical manifest specification
- **THEN** its stdout row has state `mismatch`, stderr contains a warning naming the dependency, and exit status is 0

#### Scenario: Invalid manifest produces no rows
- **WHEN** the manifest is invalid and `fun list` runs
- **THEN** stderr receives the line-numbered diagnostic, stdout is empty, and exit status is 1

### Requirement: Ordering, unbounded iteration, and build isolation
Commands that verify and record a specification SHALL order verification and installation first, marker write second, and manifest edit last, leaving the manifest byte-identical on earlier failures. Commands SHALL process every dependency without a fixed cap or truncation using dynamically allocated collections. `fun build` SHALL read the manifest without writing it, leaving `fun.ini` byte-identical.

#### Scenario: Failed verification leaves manifest byte-identical
- **WHEN** `fun add` or `fun update` fails during resolution, download, digest verification, extraction, or swap
- **THEN** the manifest is byte-identical to its pre-command bytes and exit status is 1

#### Scenario: Many dependencies are all processed in order
- **WHEN** a manifest contains 64 dependency entries and `fun list` or `fun install` runs
- **THEN** all 64 entries are reported or attempted in manifest order with none dropped or truncated

#### Scenario: Build preserves manifest bytes
- **WHEN** `fun build` runs in a project whose `fun.ini` contains settings and dependency lines
- **THEN** the generated platform script includes every installed vendor directory and `fun.ini` is byte-identical before and after the build
