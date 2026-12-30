# dependency-specification Specification

## Purpose

Defines how dependency specification values in `fun.ini` are accepted, rejected, named, and rendered canonically, including strict URL schemes, source kinds, suffixes, reference validation, and digest normalization.

## ADDED Requirements

### Requirement: Strict URL scheme recognition
The system SHALL accept only the lowercase schemes `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, and `file://`. Missing-scheme inputs, bare filesystem paths, SCP-style inputs, legacy scheme prefixes, unknown or uppercase schemes, and recognized schemes without `://` SHALL be rejected with distinct diagnostics naming the failure category.

#### Scenario: Accepted strict schemes
- **WHEN** specifications use each of `github://owner/repo`, `https://host/lib.git`, `http://host/lib`, `ssh://host/lib`, `git://host/lib.git`, `git+file://../repo`, and `file://../lib` in valid form
- **THEN** each is accepted with its scheme and source bytes preserved

#### Scenario: Legacy and unsupported forms rejected
- **WHEN** `git:user/repo`, `git@host:user/repo.git`, `../lib`, `/opt/lib`, `ftp://host/lib`, `GITHUB://owner/repo`, or an empty specification is parsed
- **THEN** each is rejected with the corresponding missing-scheme, unknown-scheme, or malformed-scheme diagnostic

#### Scenario: Recognized scheme without double slash
- **WHEN** `github:owner/repo`, `https:/host/repo`, or a bare `github://` is parsed
- **THEN** each is rejected with the malformed-scheme or malformed-source diagnostic

### Requirement: Source kinds and transports
The system SHALL classify accepted specifications into three source kinds: `github://<owner>/<repo>` uses release-archive transport; `https://`, `http://`, `ssh://`, `git://`, and `git+file://` use git transport; `file://` uses filesystem-copy transport. GitHub payloads are exactly owner/repo, git locators require a non-empty authority and non-empty userinfo and host when userinfo is present, and empty or malformed payloads SHALL be rejected as malformed source specifications.

#### Scenario: Source kind transports
- **WHEN** `github://owner/repo`, `https://host/lib@v1`, and `file://../lib` are parsed
- **THEN** the transports are release-archive, git, and filesystem copy respectively

#### Scenario: Malformed GitHub payload
- **WHEN** `github:///repo`, `github://owner`, or `github://owner/repo/extra` is parsed
- **THEN** each is rejected as a malformed source specification

#### Scenario: Missing or empty authority rejected
- **WHEN** `https:///user/lib.git` or `ssh://@host/lib` is parsed
- **THEN** each is rejected as a malformed source specification

#### Scenario: SSH userinfo with reference
- **WHEN** `ssh://git@host/lib.git@release-1` is parsed
- **THEN** it is accepted with the userinfo preserved in the locator and reference `release-1`

### Requirement: Optional reference and digest suffixes
Specifications SHALL accept an optional `@<ref>` reference and optional `#sha256=<64 hex>` digest. A reference is split at the scheme-specific rightmost `@` in the path or payload; an `@` in a git authority is userinfo, and `file://` never splits a reference (any `@` is a path byte). Digest hex SHALL be normalized to lowercase; invalid digest length, characters, or any other `#` fragment SHALL be rejected with distinct diagnostics.

#### Scenario: GitHub source with reference and digest
- **WHEN** `github://owner/repo@v1.2.3#sha256=0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF` is parsed
- **THEN** it is accepted with reference `v1.2.3` and the digest normalized to lowercase

#### Scenario: Reference split respects authority
- **WHEN** `ssh://git@host/lib.git@release-1` and `https://host/lib@v1#sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef` are parsed
- **THEN** both are accepted with their references and digests recorded

#### Scenario: File path treats at sign as path byte
- **WHEN** `file://../shared@v1` is parsed
- **THEN** it is accepted with raw path `../shared@v1` and no reference

#### Scenario: Invalid digest rejected
- **WHEN** a digest has 63 or 65 hex characters, contains a non-hex character, or uses a fragment other than `sha256=`
- **THEN** each is rejected with a distinct invalid-digest diagnostic

### Requirement: Reference format and latest restriction
References SHALL be validated with git check-ref-format-style rules and a maximum length of 255 bytes. Empty, invalid-format, and overlong references SHALL each produce a distinct diagnostic; a 255-byte valid reference SHALL be accepted. The reference `latest` SHALL be accepted only for `github://` sources; for other source kinds that accept references it SHALL be rejected, and the literal path `latest` in a `file://` source is a path, not a reference.

#### Scenario: Empty and invalid references rejected
- **WHEN** `github://owner/repo@`, `https://host/repo@bad..ref`, `https://host/repo@/lead`, or `https://host/repo@trail.lock` is parsed
- **THEN** each is rejected with the empty-reference or invalid-reference diagnostic

#### Scenario: Reference length boundary
- **WHEN** a specification carries a valid reference of exactly 255 bytes or longer than 255 bytes
- **THEN** the 255-byte reference is accepted and the overlong reference is rejected with the overlong-reference diagnostic

#### Scenario: Latest allowed only for GitHub
- **WHEN** `github://owner/repo@latest`, `https://host/repo@latest`, `git+file://../repo@latest`, and `file://../latest` are parsed
- **THEN** the GitHub latest is accepted, both non-GitHub `@latest` references are rejected, and the file path is accepted with no reference

### Requirement: Default dependency name derivation
The default dependency name SHALL be the final path component after ignoring trailing `/` and `\`, with one case-sensitive trailing `.git` removed. It SHALL be unavailable when no final component exists, when the component is `.` or `..` or a bare Windows drive designator, or when removing one trailing `.git` leaves it empty. `.GIT` SHALL NOT be stripped and raw paths SHALL treat `/` and `\` as separators.

#### Scenario: Default names from each source kind
- **WHEN** `github://owner/tool@latest`, `https://host/org/my-lib.git@main`, `git+file://../repo`, and `file://C:\libs\shared` are parsed
- **THEN** their default names are `tool`, `my-lib`, `repo`, and `shared` respectively

#### Scenario: Trailing separator and git suffix rules
- **WHEN** `file://../shared/`, `file://repo.git.git`, and `file://lib.GIT` are parsed
- **THEN** their default names are `shared`, `repo.git`, and `lib.GIT` respectively

#### Scenario: No usable final component
- **WHEN** `file:///`, `file://../`, `file://.`, `file://..`, `file://C:/`, `file://C:`, or `file://.git` is parsed
- **THEN** the specification is accepted and no default name is available

### Requirement: Canonical rendering and pure processing
Rendering a parsed specification SHALL emit the full source bytes, then optional `@<ref>`, then optional lowercase `#sha256=` digest, round-tripping every accepted form and normalizing uppercase digests. Parsing, rendering, and default-name derivation SHALL be pure: no filesystem, network, git, or digest verification, with identical results on Windows and Linux including drive and UNC raw paths.

#### Scenario: Round-trip accepted forms
- **WHEN** an accepted specification of any source kind is parsed and then rendered
- **THEN** the rendered bytes equal the input except an uppercase digest is emitted lowercase

#### Scenario: Nonexistent path and unverified digest
- **WHEN** `file://../does-not-exist#sha256=0000000000000000000000000000000000000000000000000000000000000000` is parsed
- **THEN** it is accepted without checking path existence or digest correctness

#### Scenario: Rendering buffer too small
- **WHEN** rendering is given a buffer smaller than the canonical specification plus terminator
- **THEN** it fails with the buffer-too-small error and writes no truncated output
