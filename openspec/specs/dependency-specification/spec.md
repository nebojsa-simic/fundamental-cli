# dependency-specification Specification

## Purpose

Defines how dependency specification values in `fun.ini` are accepted, rejected, named, and rendered canonically. Processing is pure and performs no I/O, resolution, or verification.

## Requirements

### Requirement: GitHub source specifications
The system SHALL accept `github://<owner>/<repo>` specifications with an optional `@<ref>` reference and optional `#sha256=<64 hex>` digest. Owner and repo SHALL be non-empty path segments with no extra segments and SHALL NOT contain `@`. GitHub sources SHALL use release-archive transport, distinct from git and file transports. Malformed GitHub payloads SHALL be rejected as malformed source specifications.

#### Scenario: GitHub source with reference and digest
- **WHEN** `github://nebojsa-simic/fundamental@v0.3.1#sha256=0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF` is parsed
- **THEN** it is accepted as a GitHub source with release-archive transport, reference `v0.3.1`, and the digest normalized to lowercase

#### Scenario: Bare GitHub source
- **WHEN** `github://owner/repo` is parsed
- **THEN** it is accepted as a GitHub source with release-archive transport, no reference, and no digest

#### Scenario: Malformed GitHub payload
- **WHEN** `github:///repo`, `github://owner`, or `github://owner/repo/extra` is parsed
- **THEN** each is rejected with the malformed source error

#### Scenario: Extra at sign in GitHub payload
- **WHEN** `github://owner/repo@v1@v2` is parsed
- **THEN** it is rejected with the malformed source error because the remaining repo segment contains `@`

### Requirement: Git transport URL specifications
The system SHALL accept `https://`, `http://`, `ssh://`, and `git://` git transport specifications with an optional `@<ref>` reference and optional `#sha256=<64 hex>` digest. The locator SHALL contain a non-empty authority; when the authority includes userinfo, both userinfo and host SHALL be non-empty. An `@` in the authority SHALL be userinfo, not a reference separator; a reference suffix SHALL be separated from the path portion only. These specifications SHALL use git transport.

#### Scenario: Each git transport scheme accepted
- **WHEN** `https://github.com/user/lib.git@main`, `http://host/lib`, `ssh://host/lib@v1`, and `git://host/user/lib.git` are parsed
- **THEN** each is accepted with git transport, its scheme and locator preserved, and its optional reference preserved

#### Scenario: SSH userinfo without reference
- **WHEN** `ssh://git@host/user/lib.git` is parsed
- **THEN** it is accepted with no reference and locator `ssh://git@host/user/lib.git`

#### Scenario: SSH userinfo with reference
- **WHEN** `ssh://git@host/user/lib.git@release-1` is parsed
- **THEN** it is accepted with locator `ssh://git@host/user/lib.git` and reference `release-1`

#### Scenario: Git transport with digest
- **WHEN** `https://github.com/user/lib.git@v1#sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef` is parsed
- **THEN** it is accepted with both the reference and digest recorded

#### Scenario: Missing authority
- **WHEN** `https:///user/lib.git` or `ssh://@host/lib` is parsed
- **THEN** each is rejected with the malformed source error

### Requirement: Local git source specifications
The system SHALL accept `git+file://<path>[@<ref>][#sha256=<64 hex>]` specifications for local git repositories. The raw path SHALL be preserved verbatim and MAY be relative, absolute, a Windows drive path, or a UNC path. The path SHALL be non-empty. Reference and digest suffixes SHALL be optional. Local git specifications SHALL use git transport.

#### Scenario: Relative local git path
- **WHEN** `git+file://../local-lib@main` is parsed
- **THEN** it is accepted with git transport, raw path `../local-lib`, and reference `main`

#### Scenario: Windows drive local git path
- **WHEN** `git+file://C:/work/local-lib@v2` is parsed
- **THEN** it is accepted with raw path `C:/work/local-lib` and reference `v2`

#### Scenario: UNC local git path with digest
- **WHEN** `git+file://\\server\share\local-lib#sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef` is parsed
- **THEN** it is accepted with raw path `\\server\share\local-lib`, no reference, and the digest recorded

#### Scenario: Empty local git path
- **WHEN** `git+file://` or `git+file://@main` is parsed
- **THEN** each is rejected with the malformed source error

### Requirement: File source specifications
The system SHALL accept `file://<path>[#sha256=<64 hex>]` specifications for filesystem copies. The raw path SHALL be preserved verbatim and MAY be relative, absolute, a Windows drive path, or a UNC path. The path SHALL be non-empty. A `#` always begins a digest fragment and is not part of a raw path. A `file://` specification SHALL NOT parse a reference suffix; any `@` in the path is part of the path. File specifications SHALL use file transport.

#### Scenario: File sources with relative, absolute, drive, and UNC paths
- **WHEN** `file://../shared`, `file:///opt/shared`, `file://C:\libs\shared`, and `file://\\server\share\shared` are parsed
- **THEN** each is accepted with file transport, its raw path preserved verbatim, and no reference

#### Scenario: At sign in a file path
- **WHEN** `file://../shared@v1` is parsed
- **THEN** it is accepted with raw path `../shared@v1` and no reference

#### Scenario: File source with digest
- **WHEN** `file://../shared#sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef` is parsed
- **THEN** it is accepted as a file source with the digest recorded

#### Scenario: Empty file path
- **WHEN** `file://` is parsed
- **THEN** it is rejected with the malformed source error

### Requirement: Strict scheme recognition
The system SHALL recognize only the lowercase URL schemes `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, and `file://`. Missing-scheme inputs, bare filesystem paths, unknown schemes, and recognized schemes not followed by `//` SHALL be rejected with distinct diagnostics naming the failure category.

#### Scenario: Missing scheme and bare paths
- **WHEN** `../local-lib`, `/opt/local-lib`, `local`, `git@github.com:user/repo.git`, `C:\libs\local-lib`, `C:/libs/local-lib`, or `C://libs/x` is parsed
- **THEN** each is rejected with the missing-scheme error

#### Scenario: Unknown scheme
- **WHEN** `local:path`, `local://path`, `ftp://host/repo`, or `GITHUB://owner/repo` is parsed
- **THEN** each is rejected with the unknown-scheme error

#### Scenario: Recognized scheme without double slash
- **WHEN** `github:owner/repo`, `git:user/repo`, or `https:/host/repo` is parsed
- **THEN** each is rejected with the malformed-scheme error

#### Scenario: Empty input
- **WHEN** an empty specification is parsed
- **THEN** it is rejected with the missing-scheme error

#### Scenario: Bare recognized scheme prefix
- **WHEN** `github://`, `https://`, or `git://` is parsed
- **THEN** each is rejected with the malformed source error

### Requirement: Reference validation
The system SHALL validate `@<ref>` references with git check-ref-format-style rules and a maximum length of 255 bytes. Empty, invalid-format, and overlong references SHALL each produce a distinct diagnostic. A 255-byte valid reference SHALL be accepted.

#### Scenario: Empty reference
- **WHEN** `github://owner/repo@` is parsed
- **THEN** it is rejected with the empty-reference error

#### Scenario: Invalid reference format
- **WHEN** `https://host/repo@bad..ref`, `https://host/repo@/lead`, or `https://host/repo@trail.lock` is parsed
- **THEN** each is rejected with the invalid-reference error

#### Scenario: Overlong reference
- **WHEN** a specification carries a reference longer than 255 bytes
- **THEN** it is rejected with the overlong-reference error

#### Scenario: Maximum length reference
- **WHEN** a specification carries a valid reference of exactly 255 bytes
- **THEN** it is accepted

### Requirement: Latest reference restriction
The system SHALL accept the reference `latest` only for `github://` sources. For every other source kind that accepts references, `latest` SHALL be rejected with a distinct diagnostic. The literal path `latest` in a `file://` source is a path, not a reference.

#### Scenario: Latest on GitHub source
- **WHEN** `github://owner/repo@latest` is parsed
- **THEN** it is accepted with reference `latest`

#### Scenario: Latest on non-GitHub source
- **WHEN** `https://host/repo@latest` or `git+file://../repo@latest` is parsed
- **THEN** each is rejected with the latest-not-supported error

#### Scenario: Latest in a file path
- **WHEN** `file://../latest` is parsed
- **THEN** it is accepted with raw path `../latest` and no reference

### Requirement: Digest validation and normalization
Every accepted source kind SHALL accept an optional `#sha256=` fragment containing exactly 64 hexadecimal characters, and SHALL accept the digest being present or absent. Valid uppercase hexadecimal input SHALL be normalized to lowercase. Invalid digest length and invalid digest characters SHALL produce distinct diagnostics. Any other `#` fragment SHALL be rejected.

#### Scenario: Uppercase digest normalized
- **WHEN** a specification with a valid uppercase hexadecimal digest is parsed
- **THEN** it is accepted and the stored digest is lowercase

#### Scenario: Absent digest
- **WHEN** a valid specification without any `#` fragment is parsed
- **THEN** it is accepted with no digest

#### Scenario: Invalid digest length
- **WHEN** `#sha256=` is followed by 63 or 65 hexadecimal characters
- **THEN** it is rejected with the invalid-digest-length error

#### Scenario: Invalid digest characters
- **WHEN** `#sha256=` is followed by 64 characters containing a non-hexadecimal character
- **THEN** it is rejected with the invalid-digest-characters error

#### Scenario: Unsupported fragment
- **WHEN** a specification contains `#md5=0123` or another fragment not using the `sha256=` prefix
- **THEN** it is rejected with the invalid-digest-format error

#### Scenario: Literal hash in raw path
- **WHEN** `file://../share#1` or `git+file://../repo#frag` is parsed
- **THEN** each is rejected with the invalid-digest-format error

### Requirement: Canonical rendering round-trip
Rendering a parsed specification SHALL emit the full source text (scheme, `://`, and locator, excluding reference and digest), then optional `@<ref>`, then optional `#sha256=` digest, preserving the source bytes verbatim. Every accepted specification SHALL round-trip exactly, except an uppercase digest SHALL be emitted lowercase. Rendering SHALL fail with a buffer-too-small error when the caller-provided output buffer cannot hold the result.

#### Scenario: Round-trip every accepted form
- **WHEN** an accepted specification of any source kind, with or without reference and digest, is parsed and then rendered
- **THEN** the rendered text equals the original input

#### Scenario: Round-trip normalizes digest
- **WHEN** an accepted specification with an uppercase digest is rendered
- **THEN** the rendered digest is lowercase and all other bytes match the input

#### Scenario: Output buffer too small
- **WHEN** rendering is requested with an output buffer smaller than the canonical specification plus terminator
- **THEN** rendering fails with the buffer-too-small error and emits no truncated specification

### Requirement: Default dependency name
The default dependency name SHALL be the final path component after ignoring trailing `/` and `\`. It SHALL be unavailable when no final component exists, when the component is `.` or `..` or a bare Windows drive designator such as `C:`, or when removing one case-sensitive trailing `.git` leaves it empty. Only one `.git` suffix SHALL be removed and `.GIT` SHALL NOT be stripped. Raw paths SHALL treat `/` and `\` as separators.

#### Scenario: Default names from each source kind
- **WHEN** `github://owner/tool@latest`, `https://host/org/my-lib.git@main`, `git+file://../local-lib`, and `file://C:\libs\shared` are parsed
- **THEN** their default names are `tool`, `my-lib`, `local-lib`, and `shared` respectively

#### Scenario: Trailing separator ignored
- **WHEN** `file://../shared/` or `https://host/org/my-lib.git/` is parsed
- **THEN** the default name is `shared` or `my-lib` respectively

#### Scenario: No usable final component
- **WHEN** `file:///`, `file://../`, `file://.`, `file://..`, `file://C:/`, `file://C:`, or `file://.git` is parsed
- **THEN** the specification is accepted and no default name is available

#### Scenario: Case-sensitive single git suffix removal
- **WHEN** `file://repo.git.git` or `file://lib.GIT` is parsed
- **THEN** the default names are `repo.git` and `lib.GIT` respectively

### Requirement: Default name result handling
The system SHALL distinguish a successful default name, no available default name, too-small caller output buffer, and invalid arguments with distinct results. No-name and too-small results SHALL NOT write a truncated name. The reported length SHALL be the name length excluding terminator on success, the required name length on buffer-too-small, and zero when no name is available.

#### Scenario: Default name output buffer too small
- **WHEN** default-name derivation is requested with an output buffer smaller than the name plus terminator
- **THEN** it returns the buffer-too-small result, writes no truncated name, and reports the required name length

#### Scenario: Default name unavailable result
- **WHEN** default-name derivation is requested for `file:///`
- **THEN** it returns the no-name result and reports length zero

#### Scenario: Default name success result
- **WHEN** default-name derivation is requested for `github://owner/tool` with sufficient output space
- **THEN** it returns success, writes `tool` plus a NUL terminator, and reports length four

### Requirement: Pure specification processing
Parsing, rendering, and default-name derivation SHALL be pure and SHALL NOT perform filesystem, network, git, or other I/O. They SHALL NOT check path existence or digest correctness. Results SHALL depend only on input bytes and SHALL be identical on Windows and Linux, including for Windows drive and UNC paths.

#### Scenario: Nonexistent path and unverified digest
- **WHEN** `file://../does-not-exist#sha256=0000000000000000000000000000000000000000000000000000000000000000` is parsed
- **THEN** it is accepted without checking whether the path exists or whether the digest matches any content

#### Scenario: Windows path parsed identically on both platforms
- **WHEN** `file://C:\libs\shared` or `git+file://\\server\share\repo@v1` is parsed on Windows or Linux
- **THEN** the parsed source, reference, transport, and default name are identical on both platforms
