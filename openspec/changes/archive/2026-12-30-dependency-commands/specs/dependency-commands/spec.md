# dependency-commands Specification

## Purpose

Defines the CLI dependency commands `add`, `install`, `remove`, and `list`: argument handling, verification and pinning order, installed-state reporting, exact output and exit behavior, failure aggregation, and the invariants that protect the manifest from unverified entries.

## ADDED Requirements

### Requirement: Command surface and exit status

The CLI SHALL register `add`, `install`, `remove`, `list`, and `update`. Success SHALL exit 0; usage errors, invalid specifications or names, manifest errors, install failures, marker failures, and removal failures SHALL exit 1. Normal results SHALL go to stdout and errors and warnings to stderr. Commands SHALL reject wrong argument counts with a usage error on stderr and exit 1 without reading or changing files.

#### Scenario: Dependency commands are registered

- **WHEN** `fun add`, `fun install`, `fun remove`, or `fun list` is invoked
- **THEN** the command is dispatched to its implementation rather than reported as an unknown command

#### Scenario: Wrong argument count rejects with usage error

- **WHEN** `fun add` has no specification, `fun install` has an extra argument, `fun remove` has no name or too many arguments, `fun list` has an extra argument, or `fun update` receives one operand or more than two operands
- **THEN** stderr receives the exact usage line (`Error: usage: fun add <spec>`, `Error: usage: fun install`, `Error: usage: fun remove <name>`, `Error: usage: fun list`, or `Error: usage: fun update [<name> <reference>]`), stdout is empty, files are unchanged, and the exit status is 1

#### Scenario: Manifest diagnostic goes to stderr with line numbers

- **WHEN** a dependency command reads a manifest containing an invalid dependency line on line 4
- **THEN** stderr receives the manifest formatter's `fun.ini:4: ...` diagnostic, stdout is empty for `list`, and the exit status is 1

### Requirement: Pinned specification forms

After successful verification, a command SHALL build a canonical pinned specification through the shared specification renderer: GitHub uses the full source with `@<resolved tag>` (or the lowercase 40-hex commit reference when the reference is a commit) plus `#sha256=<lowercase archive digest>`; git uses the full source with `@<lowercase 40-hex resolved commit>` and no digest; file uses the canonical rendering of the input specification unchanged. The result SHALL fit the manifest value limits.

#### Scenario: GitHub latest or tag pins tag and archive digest

- **WHEN** a GitHub specification with no reference, `@latest`, or an explicit tag is verified and resolves to tag `v0.3.1` with archive digest `9f2c...`
- **THEN** the pinned specification is `<source>@v0.3.1#sha256=9f2c...` in lowercase canonical form

#### Scenario: GitHub commit reference pins lowercase commit and digest

- **WHEN** `github://owner/repo@CF640C350E5692DDD0B244B204B7D1D5FF850ED1` is verified
- **THEN** the pinned specification uses the lowercase 40-hex commit as its reference and appends `#sha256=<archive digest>`

#### Scenario: Git reference pins resolved commit without digest

- **WHEN** `https://github.com/user/lib.git@main#sha256=0000000000000000000000000000000000000000000000000000000000000000` is verified and resolves to commit `4c1f9ab0e2...`
- **THEN** the pinned specification is `https://github.com/user/lib.git@4c1f9ab0e2...` with the supplied digest removed

#### Scenario: File specification stays unpinned

- **WHEN** `file://../shared` or `file://../shared#sha256=<valid hex>` is added
- **THEN** the recorded specification is the canonical rendering of the input with no reference added

### Requirement: Add command verifies before recording

`fun add <spec>` SHALL require exactly one specification argument. It SHALL parse the specification and derive the default name, then run the manifest add-preflight validation (manifest, name, setting conflict, duplicate, spec storability, target) before any installer runs. Only after verification and installation succeed SHALL it write the marker with the pinned specification and append one manifest line. Success SHALL print `Added <name> = <pinned spec>` on stdout.

#### Scenario: Add file dependency records one line and installs

- **WHEN** a valid project manifest and `fun add file://../shared` are supplied with a readable source tree
- **THEN** `vendor/shared` contains the copied tree, `vendor/shared/.fun-installed` holds `file://../shared`, exactly one `shared = file://../shared` line is appended, stdout is `Added shared = file://../shared`, and exit status is 0

#### Scenario: Add GitHub or git dependency records pinned identity

- **WHEN** `fun add github://owner/repo@latest` or `fun add https://host/org/lib.git@main` verifies successfully
- **THEN** the appended line is the canonical pinned specification form, the marker contains those exact bytes, and stdout reports the pinned line

#### Scenario: Add preflights before installing

- **WHEN** `fun add` is given an invalid or underivable specification, a reserved or invalid derived name, a name matching a setting or existing dependency, a missing manifest, or an invalid manifest
- **THEN** the installer is not invoked, `vendor/` is unchanged, the manifest is byte-identical, stderr reports the preflight error, and exit status is 1

#### Scenario: Add install failure leaves manifest unchanged

- **WHEN** the installer fails verification, for example a digest mismatch, unavailable reference, or missing source
- **THEN** stderr receives `Error: <name>: <reason>`, no manifest line or marker is written, any previous installed tree is preserved by the installer rollback, and exit status is 1

#### Scenario: Add marker write failure fails cleanly

- **WHEN** installation succeeds but writing the marker fails
- **THEN** stderr reports `Error: <name>: <marker message>`, the manifest remains byte-identical, the verified vendor tree is present without a usable marker, and exit status is 1

#### Scenario: Add manifest append failure follows manifest contract

- **WHEN** installation and marker writing succeed but the final manifest append fails
- **THEN** stderr reports the failure and exit status is 1; a pre-replacement failure leaves the manifest byte-identical, while a post-replacement write error may leave the complete appended line on disk, and the verified vendor tree and marker are not rolled back

### Requirement: Install command installs recorded specifications

`fun install` SHALL take no arguments, read and validate the manifest, and install exactly the recorded dependencies in manifest order without changing `fun.ini` or resolving new pins. For each successful dependency it SHALL write the marker with the canonical manifest specification and print `Installed <name>` on stdout. A marker write failure SHALL be reported as that dependency's failure.

#### Scenario: Install processes every manifest dependency

- **WHEN** a manifest records one GitHub, one git, and one file dependency and `fun install` runs successfully
- **THEN** all three vendor directories are installed, each marker contains the canonical manifest specification, stdout has one `Installed <name>` line per dependency in manifest order, `fun.ini` is byte-identical, and exit status is 0

#### Scenario: Install does not rewrite unpinned or pinned lines

- **WHEN** the manifest records a GitHub dependency with `@latest` or an unpinned git reference and `fun install` succeeds
- **THEN** the manifest line remains exactly as recorded and the marker stores the canonical recorded specification

#### Scenario: Install with no dependencies succeeds silently

- **WHEN** the manifest is valid and contains no dependency entries
- **THEN** stdout and stderr are empty and exit status is 0

#### Scenario: Install rejects invalid manifest before installing

- **WHEN** the manifest contains a structural or dependency error and `fun install` runs
- **THEN** stderr receives the line-numbered diagnostic, no installer runs, and exit status is 1

### Requirement: Install reports every failure

`fun install` SHALL continue after a dependency installation or marker failure, process all remaining dependencies in manifest order, and report each failure on stderr as `Error: <name>: <reason>`. The command SHALL exit 0 only when every recorded dependency succeeded.

#### Scenario: Two broken dependencies are both reported

- **WHEN** the manifest contains two dependencies whose installations fail and one whose installation succeeds
- **THEN** stderr contains one `Error: <name>: <reason>` line for each broken dependency, stdout contains `Installed <name>` for the successful one, all three were attempted, and exit status is 1

#### Scenario: Failure does not stop later dependencies

- **WHEN** the first of three dependencies fails and the next two succeed
- **THEN** the next two are installed and marked after the first failure and exit status is 1

#### Scenario: Marker failure is reported as dependency failure

- **WHEN** a dependency installs successfully but its marker cannot be written
- **THEN** stderr reports `Error: <name>: ...`, remaining dependencies are still processed, and exit status is 1

### Requirement: Remove command deletes line and vendor directory

`fun remove <name>` SHALL require exactly one name and validate the manifest and requested name before changes. It SHALL delete the dependency line through the manifest writer when present, warning on stderr without failing when absent. It SHALL remove `vendor/<name>` only when it is a real directory, warning without failing when absent, and leaving non-directory entries such as files, symlinks, or reparse points untouched without following them. Setting names SHALL be rejected with exit 1.

#### Scenario: Remove existing dependency deletes line and directory

- **WHEN** manifest dependency `shared` and real directory `vendor/shared` exist and `fun remove shared` runs
- **THEN** the manifest line is deleted with other bytes unchanged, `vendor/shared` is removed, stdout is `Removed shared`, and exit status is 0

#### Scenario: Missing line warns without failing

- **WHEN** manifest has no dependency named `ghost` and `vendor/ghost` does not exist
- **THEN** stderr contains warnings that the dependency line and vendor directory are absent, stdout is empty, the manifest is byte-identical, and exit status is 0

#### Scenario: Missing vendor directory warns but deletes line

- **WHEN** manifest dependency `shared` exists but `vendor/shared` is absent
- **THEN** the manifest line is deleted, stderr warns that the vendor directory is absent, stdout is `Removed shared`, and exit status is 0

#### Scenario: Remove does not follow linked vendor entry

- **WHEN** `vendor/shared` is a symbolic link, junction, or regular file
- **THEN** the entry and its link target are left unchanged, stderr warns that it is not a directory, the manifest line is still deleted if present, and exit status is 0

#### Scenario: Remove rejects setting and invalid names

- **WHEN** the requested name matches a project setting or fails dependency name validation
- **THEN** stderr reports the error, the manifest and vendor directory are unchanged, and exit status is 1

#### Scenario: Remove rejects invalid manifest before changes

- **WHEN** the manifest is invalid and `fun remove shared` runs
- **THEN** stderr receives the line-numbered diagnostic, neither manifest nor vendor directory changes, and exit status is 1

#### Scenario: Manifest line removal failure aborts before vendor deletion

- **WHEN** removing an existing manifest dependency line fails during manifest validation/write or a post-replacement writer error
- **THEN** stderr reports the manifest diagnostic, exit status is 1, stdout contains no `Removed <name>`, the vendor directory is left untouched, and the manifest follows the manifest module contract (pre-replacement failure leaves it byte-identical; post-replacement write error may leave the complete deleted line on disk)

#### Scenario: Vendor removal failure exits non-zero

- **WHEN** the manifest line is deleted but removing the real `vendor/<name>` directory fails
- **THEN** stderr reports `Error: <name>: <reason>`, the manifest line remains deleted, and exit status is 1

### Requirement: List command reports dependency state

`fun list` SHALL take no arguments, validate the manifest, and print one tab-separated stdout row `<name>\t<kind>\t<identity>\t<state>` per dependency in manifest order. `<kind>` is `github`, `git`, or `file`; `<identity>` is the canonical `@<ref>` and/or `#sha256=<digest>` suffix or `-` when neither exists; `<state>` is `installed`, `missing`, or `mismatch`. It SHALL exit 0 for a valid manifest even when warnings are printed.

#### Scenario: List prints rows for all source kinds

- **WHEN** the manifest records a pinned GitHub dependency, a git dependency pinned to a commit, and a file dependency, with matching markers
- **THEN** stdout has three tab-separated rows in manifest order with kinds `github`, `git`, and `file`, identities `@v0.3.1#sha256=<digest>`, `@<commit>`, and `-`, state `installed`, and exit status is 0

#### Scenario: List identity handles partial and absent suffixes

- **WHEN** a GitHub line has only a reference, a git line has no reference, and a file line has a digest
- **THEN** identities are `@<ref>`, `-`, and `#sha256=<digest>` respectively

#### Scenario: Missing vendor directory flags missing

- **WHEN** a listed dependency has no real `vendor/<name>` directory
- **THEN** its stdout row has state `missing`, stderr contains `Warning: dependency '<name>' has no installed vendor directory (vendor/<name>)`, and exit status is 0

#### Scenario: Digest or marker mismatch flags mismatch

- **WHEN** a listed dependency has a real vendor directory whose marker is absent or differs from the canonical manifest specification
- **THEN** its stdout row has state `mismatch`, stderr contains `Warning: dependency '<name>' installed copy does not match the manifest`, and exit status is 0

#### Scenario: Invalid manifest produces no rows

- **WHEN** the manifest is invalid and `fun list` runs
- **THEN** stderr receives the line-numbered diagnostic, stdout is empty, and exit status is 1

### Requirement: Dependency iteration has no silent cap

Commands that process all manifest dependencies SHALL copy each dependency's name and value out of the callback scope and grow their collection dynamically with fundamental memory APIs. They SHALL NOT impose a fixed dependency, vendor, or output cap, and SHALL NOT silently skip or truncate dependencies. Allocation failure SHALL be reported on stderr and exit 1.

#### Scenario: Many dependencies are all processed in order

- **WHEN** a manifest contains 64 dependency entries and `fun list` or `fun install` runs
- **THEN** all 64 entries are reported or attempted in manifest order with none dropped or truncated

#### Scenario: Manifest values survive callback return

- **WHEN** manifest dependency names and values are collected during the manifest visitor and used after the callback returns
- **THEN** each collected record has its own copied NUL-terminated name and value and no callback-scoped slice is referenced

### Requirement: Verification precedes manifest edits

Commands that verify and record a new specification SHALL order operations as verification and installation first, marker write second, and manifest edit last. A failure at any earlier step SHALL leave the manifest byte-identical. No command SHALL leave the manifest referring to a dependency whose verification failed; `fun install` and `fun list` SHALL never modify the manifest.

#### Scenario: Failed verification leaves manifest byte-identical

- **WHEN** `fun add` or `fun update` fails during resolution, download, digest verification, extraction, or swap
- **THEN** the manifest is byte-identical to its pre-command bytes and exit status is 1

#### Scenario: Failed marker write leaves manifest byte-identical

- **WHEN** verification succeeds but writing `vendor/<name>/.fun-installed` fails during `add` or `update`
- **THEN** the manifest remains byte-identical and exit status is 1

#### Scenario: Failed manifest edit follows manifest contract

- **WHEN** verification and marker writing succeed but the final manifest add or update edit fails
- **THEN** stderr reports the failure and exit status is 1; a pre-replacement failure leaves the manifest byte-identical, while a post-replacement write error may leave the complete edit on disk without rollback of the verified vendor tree or marker

#### Scenario: Install and list never edit the manifest

- **WHEN** `fun install` or `fun list` runs, whether it succeeds or fails
- **THEN** `fun.ini` is byte-identical and no manifest file is created when absent

### Requirement: Build leaves the manifest byte-identical

The build command and its scanner and generator SHALL continue to read `fun.ini` through config getters only and SHALL NOT create, truncate, write, or replace the manifest. Running `fun build` on a project with a valid flat dependency manifest SHALL leave `fun.ini` byte-identical.

#### Scenario: Build preserves manifest bytes

- **WHEN** `fun build` runs in a project whose `fun.ini` contains settings and dependency lines
- **THEN** the generated platform script includes every installed vendor directory and `fun.ini` is byte-identical before and after the build

#### Scenario: Build with dependencies does not create or modify a marker

- **WHEN** `fun build` runs with installed vendor dependencies whose `.fun-installed` markers are present or absent
- **THEN** no command marker is created or modified by the build and `fun.ini` remains byte-identical
