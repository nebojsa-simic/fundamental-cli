# dependency-manifest Specification

## Purpose

Defines how the system reads, validates, classifies, and edits flat `fun.ini` dependency lines through the fundamental config library, with structured line-numbered diagnostics, duplicate-name rejection, and the generated initial manifest.

## ADDED Requirements

### Requirement: Config-library manifest access
`fun.ini` SHALL be read, validated, classified, and edited only through a caller-initialized fundamental `Config` for application `fun` at `{exe_dir}/fun.ini`, using the config library's INI scanner, validator, and single-key writer. No other INI parser or path lookup SHALL be introduced, and a missing manifest SHALL read as an empty manifest.

#### Scenario: Read uses the Config manifest target
- **WHEN** a caller initializes a Config for application `fun` whose executable directory contains a scratch `fun.ini` and reads the manifest
- **THEN** entries are read from that scratch `fun.ini` and no repository-root or current-directory manifest is consulted

#### Scenario: Missing manifest reads as empty
- **WHEN** the manifest is read and `fun.ini` does not exist at the Config target path
- **THEN** the read succeeds with zero entries and no error or diagnostic

### Requirement: Flat key classification
The manifest SHALL be a flat `key = value` dialect with no section headers: `name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, and `cpu` are settings, and every other key is a dependency parsed as a specification. Within the config library's 2 MiB parsed-byte cap and before the first NUL byte, section header lines, malformed lines, empty keys, overlong entries, and duplicate keys SHALL be rejected line-numbered; blank and comment lines are accepted.

#### Scenario: Setting and dependency classification
- **WHEN** a manifest contains `name = app` and `fundamental = github://owner/repo@v1` on line 3
- **THEN** `name` is classified as a setting and `fundamental` as a dependency with parsed GitHub specification and line number 3

#### Scenario: Section header line rejected
- **WHEN** a legacy manifest contains a section header line
- **THEN** validation rejects the manifest with a line-numbered malformed-line error rather than parsing a section

#### Scenario: Duplicate key reports later line
- **WHEN** two entries use the same key and the second occurrence is on line 4
- **THEN** validation rejects the manifest with a duplicate-key error at line 4 naming that key

#### Scenario: Blank and comment lines accepted
- **WHEN** a manifest contains blank lines and lines starting with `;` or `#`
- **THEN** validation reports no issue for those lines

#### Scenario: Classification is case-sensitive
- **WHEN** a manifest contains an entry key `Name` with a non-specification value
- **THEN** `Name` is treated as a dependency and rejected with the invalid-dependency-specification error

### Requirement: Config input bounds
Config scanners SHALL bound manifest parsing to a 2 MiB (`CONFIG_INI_MAX_BYTES`) total parsed-byte cap and to the first NUL byte (NUL-as-EOF). Entries beyond the cap or at/after the first NUL byte are outside the supported contract and are not parsed; writers preserve bytes after a NUL. The manifest module SHALL add no separate size or NUL probe.

#### Scenario: Manifest beyond config byte cap is bounded
- **WHEN** a manifest exceeds the config library's 2 MiB total parsed-byte cap
- **THEN** validation and classification parse only bytes within the cap, later entries are not parsed, and the no-silent-skip guarantee applies only within the cap

#### Scenario: Manifest containing a NUL byte is bounded
- **WHEN** a manifest contains a NUL byte before the 2 MiB cap followed by further entry lines
- **THEN** config scanners treat the NUL as end of input, entries at or after it are not parsed, and such manifests are outside the supported contract

### Requirement: Flat dependency value validation
Every dependency entry value SHALL parse as a valid dependency specification with the shared parser. Invalid values SHALL be rejected with a line-numbered diagnostic naming the entry key and value, never silently skipped, including bare paths, SCP-style or legacy scheme prefixes, unknown or malformed schemes, invalid references or digests, and `latest` outside GitHub.

#### Scenario: Invalid legacy and bare values rejected
- **WHEN** a flat manifest contains `dep = ../lib`, `dep = git:user/repo`, `dep = git@host:repo.git`, or `dep = ftp://host/lib` on a line
- **THEN** validation rejects each with a line-numbered invalid-dependency-specification error naming the key and value

#### Scenario: Valid schemes accepted
- **WHEN** dependency values use `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, or `file://` in valid form
- **THEN** each is accepted and its parsed specification is exposed on the entry

#### Scenario: Latest outside GitHub rejected
- **WHEN** a dependency value is `https://host/repo@latest` while another is `github://owner/repo@latest`
- **THEN** the non-GitHub value is rejected line-numbered and the GitHub value is accepted

#### Scenario: Empty dependency value rejected
- **WHEN** a flat manifest contains `dep =` with an empty value
- **THEN** validation rejects it with a line-numbered invalid-dependency-specification error naming `dep`

### Requirement: Flat dependency name validation
Dependency keys and requested names SHALL satisfy the shared package name rules (valid UTF-8, 1 to 255 bytes, not `.`/`..`, safe path component, no control bytes, Windows reserved names and `.fun-` prefix rejected, no trailing dot or space) and flat INI key representability (no `=`, CR, LF, leading `;`/`#`, or leading/trailing space or tab). Invalid existing keys SHALL fail line-numbered; invalid requested names SHALL fail before editing.

#### Scenario: Valid names accepted
- **WHEN** a dependency name is `fundamental`, `.hidden`, `my-lib`, or a valid 255-byte name
- **THEN** it passes name validation on read, edit, and rendering

#### Scenario: Invalid existing dependency name rejected line-numbered
- **WHEN** a manifest contains an invalid dependency key such as `bad/name`, a Windows reserved name, `.`, `..`, `.fun-stage`, or a trailing dot
- **THEN** validation rejects it with a line-numbered invalid-dependency-name error

#### Scenario: Invalid requested name fails before edit
- **WHEN** an edit is requested with a name starting with `.fun-` in any case, a reserved Windows name, a path separator, a control byte, a trailing dot or space, or an unrepresentable key such as `a=b`
- **THEN** the edit fails as an invalid dependency name and the manifest remains unchanged

### Requirement: Duplicate-name rejection and vendor directory naming
Edits and rendering SHALL reject duplicate dependency names, names matching project settings, and invalid names. Each dependency SHALL be installed into its own directory `vendor/<name>` (or the configured vendor root) named exactly by the validated dependency name; no two dependencies may share a name or directory, and installation SHALL never create a symlink or other link at `vendor/<name>`.

#### Scenario: Duplicate dependency name rejected
- **WHEN** adding or rendering a dependency whose name already exists
- **THEN** the operation fails with the duplicate-name error and the manifest is unchanged

#### Scenario: Setting name conflict rejected
- **WHEN** adding, updating, removing, or rendering a dependency whose name matches a known project setting
- **THEN** the operation fails with the setting-name-conflict error

#### Scenario: Installed directory uses dependency name
- **WHEN** a dependency named `shared` is installed with the default vendor root
- **THEN** its installed tree lives at `vendor/shared`, its marker at `vendor/shared/.fun-installed`, and no link exists at `vendor/shared`

### Requirement: One-line edits through the config library
Add, update, and remove SHALL change exactly one dependency line through the config library single-key writer and delete support delivered for fundamental#33: add appends `name = <canonical spec>`, update replaces only the value token, and remove deletes the line and, when present, its line ending. All other bytes, including settings, comments, blank lines, spacing, ordering, and CRLF/LF endings, SHALL remain byte-identical. Edits SHALL never create a missing manifest.

#### Scenario: Update preserves line endings and other bytes
- **WHEN** an existing dependency line in the middle of a CRLF manifest is updated
- **THEN** only that line's value changes, CRLF is preserved, and every other byte is identical

#### Scenario: Remove deletes exactly one line
- **WHEN** a dependency line in a CRLF manifest or an unterminated final line is removed
- **THEN** the removed line and, when present, its line ending are deleted, an unterminated final line loses only its own bytes, and every other byte remains identical

#### Scenario: Missing manifest not created
- **WHEN** add, update, or remove is called while `fun.ini` is missing
- **THEN** the operation fails with the not-found or dependency-not-found result and `fun.ini` remains absent

#### Scenario: Invalid existing manifest rejected before edit
- **WHEN** an edit is requested on a manifest containing duplicate keys, malformed lines, or an invalid dependency
- **THEN** the operation fails with the manifest's line-numbered error and the manifest remains unchanged

### Requirement: Structured line-numbered diagnostics
Every result code including success SHALL have a stable, non-empty, pairwise-distinct message. Diagnostics SHALL carry the 1-based line number (0 when not line-specific), bounded key and value context never truncated, and the specification error when applicable. Formatting SHALL emit `fun.ini:<line>: <message>` or `fun.ini: <message>` for line 0, then optional key, value, and spec clauses in order, escaping control bytes as `\xNN`.

#### Scenario: Line-numbered format includes context
- **WHEN** a diagnostic for an invalid dependency at line 5 with key `fundamental` and value `../lib` is formatted
- **THEN** the output begins `fun.ini:5: `, then the error message, `: key 'fundamental'`, `: value '../lib'`, and the specification message

#### Scenario: Control bytes escaped in keys and values
- **WHEN** a diagnostic key or value contains ASCII control bytes such as `0x01`, ESC, or `0x7F` and UTF-8 bytes above `0x7F`
- **THEN** control bytes are emitted as `\xNN` with uppercase hex and UTF-8 bytes are preserved verbatim

#### Scenario: Successful operation clears diagnostic
- **WHEN** a successful operation is called with a diagnostic previously holding an error
- **THEN** the diagnostic is cleared to success with line 0 and no key, value, or spec error

### Requirement: Initial flat template rendering
Rendering SHALL be pure and produce an LF-terminated flat manifest: the eight settings as `key = value` lines in documented order, a blank line, `; dependencies`, and one canonical dependency line per dependency in input order, with no section headers. Invalid or duplicate names, setting collisions, and invalid, unrepresentable, or overlong specs or values SHALL be rejected with generated line numbers.

#### Scenario: Exact flat template bytes
- **WHEN** the renderer is called with all eight setting values and dependencies including a pinned `github://owner/repo@v1.2.3#sha256=<digest>` line
- **THEN** it produces the eight setting lines in order, a blank line, `; dependencies`, and one canonical dependency line per dependency, all LF-terminated with no section headers

#### Scenario: Template with zero dependencies
- **WHEN** the renderer is called with zero dependencies
- **THEN** the output ends after the `; dependencies` LF line

#### Scenario: Renderer rejects duplicate dependency name
- **WHEN** two rendered dependencies share the same name
- **THEN** rendering fails with the duplicate-name error and writes no template
