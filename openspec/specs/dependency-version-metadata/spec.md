# dependency-version-metadata Specification

## Purpose

Defines the `vendor/<name>/VERSION` metadata file written by dependency installers so build scripts and version output can report the installed fundamental or other dependency version.

## Requirements

### Requirement: Installed dependency VERSION file content

Each successful GitHub or git dependency install SHALL write a regular file `vendor/<name>/VERSION` containing one line `<version>\n` (LF-terminated, no BOM, CR, or extra lines). `<version>` SHALL be the exact 1..255-byte resolved/given reference without encoding or truncation (NUL/CR/LF invalid); file dependencies SHALL NOT synthesize `VERSION`.

#### Scenario: GitHub absent-reference install writes resolved tag

- **WHEN** `github://owner/repo` (no reference) resolves release tag `v0.3.1` and installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly `v0.3.1\n`

#### Scenario: GitHub latest install writes resolved tag

- **WHEN** `github://owner/repo@latest` resolves release tag `v0.3.1` and installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly `v0.3.1\n`

#### Scenario: GitHub explicit tag writes given reference

- **WHEN** `github://owner/repo@v1.2.3` installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly `v1.2.3\n`

#### Scenario: GitHub commit reference writes lowercase commit

- **WHEN** `github://owner/repo@CF640C350E5692DDD0B244B204B7D1D5FF850ED1` installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly `cf640c350e5692ddd0b244b204b7d1d5ff850ed1\n`

#### Scenario: Reserved reference bytes are written verbatim

- **WHEN** `github://owner/repo@v1%2#x"y` installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly `v1%2#x"y\n` with no percent-encoding or escaping

#### Scenario: UTF-8 tag bytes are written verbatim

- **WHEN** `github://owner/repo@café/v1` with UTF-8 tag bytes `63 61 66 C3 A9 2F 76 31` installs successfully
- **THEN** `vendor/repo/VERSION` contains those same bytes followed by one LF byte (`0A`) and no encoding or truncation

#### Scenario: Unsafe-for-scripting tag bytes remain verbatim in VERSION

- **WHEN** a GitHub dependency installs with a valid tag `x"&whoami>pwn.txt&`
- **THEN** `vendor/<name>/VERSION` contains exactly `x"&whoami>pwn.txt&\n` verbatim (build-script embedding sanitizes it to `unknown` per build-generation)

#### Scenario: 255-byte tag writes exact 256-byte file

- **WHEN** a valid 255-byte tag reference installs successfully
- **THEN** `vendor/repo/VERSION` contains exactly those 255 tag bytes followed by one LF byte (256 bytes total)

#### Scenario: Git install writes resolved commit

- **WHEN** a git-transport dependency whose reference resolves to commit `4c1f9ab0e2...` installs successfully
- **THEN** `vendor/<name>/VERSION` contains the lowercase 40-hex resolved commit followed by one LF

#### Scenario: File dependency does not synthesize VERSION

- **WHEN** a `file://` dependency installs from a source tree that has no `VERSION` file
- **THEN** `vendor/<name>/VERSION` is absent; if the source tree contains a `VERSION` file its copied bytes are preserved as part of the copied tree

### Requirement: VERSION is written atomically with staged install

VERSION SHALL be written into the staged destination before the swap so a successful install exposes the new tree and VERSION together. A VERSION write failure SHALL fail installation without swapping, remove staging, and preserve any existing destination and its old VERSION; replacing an existing destination SHALL remove any stale VERSION when the new tree has none.

#### Scenario: Replacement updates VERSION with tree

- **WHEN** `vendor/<name>` has an old tree with `VERSION` `v1.0.0` and a new install of `v2.0.0` succeeds
- **THEN** `vendor/<name>/VERSION` contains `v2.0.0\n` and old-only files are gone

#### Scenario: VERSION write failure preserves existing destination

- **WHEN** writing `VERSION` into staging fails while `vendor/<name>` already exists with an old `VERSION`
- **THEN** the install fails with an I/O-class error before swap, staging is removed, and the old destination tree and old `VERSION` remain byte-identical

#### Scenario: Failed install creates no VERSION

- **WHEN** download, verification, extraction, or VERSION writing fails while `vendor/<name>` is absent
- **THEN** `vendor/<name>` and its `VERSION` remain absent and no staging or backup directory remains

#### Scenario: File replacement removes stale VERSION

- **WHEN** an existing `vendor/<name>` with `VERSION` is replaced by a `file://` source tree that has no `VERSION`
- **THEN** `vendor/<name>/VERSION` is absent after the successful replacement
