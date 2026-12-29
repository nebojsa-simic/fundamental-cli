# dependency-manifest Specification

## Purpose

Defines how the system reads, validates, classifies, and edits `fun.ini` settings and dependency lines through the fundamental config library, and how it renders the generated initial flat manifest with structured line-numbered diagnostics.

## Requirements

### Requirement: Manifest access through the config library
The manifest module SHALL read, validate, classify, and edit `{exe_dir}/fun.ini` only through a caller-initialized fundamental `Config` for application name `fun`, using the config library's INI scanner, validator, and single-key writer APIs. It SHALL NOT introduce another INI parser, line splitter, or path lookup rule. A missing manifest SHALL read as an empty manifest with no error.

#### Scenario: Read uses the Config manifest target
- **WHEN** a caller initializes a Config for application `fun` whose executable directory contains a scratch `fun.ini` and reads the manifest
- **THEN** entries are read from that scratch `fun.ini` and no repository-root or current-directory manifest is consulted

#### Scenario: Missing manifest reads as empty
- **WHEN** the manifest is read and `fun.ini` does not exist at the Config target path
- **THEN** the read succeeds with zero entries and no error or diagnostic

### Requirement: Validate-only read
A manifest read with a NULL entry visitor SHALL run structural and classification validation without emitting entries. It SHALL return success with no entries for a valid manifest, and the same line-numbered error and diagnostic as a visitor read for an invalid manifest.

#### Scenario: Null visitor validates a valid manifest
- **WHEN** a valid manifest is read with a NULL entry visitor
- **THEN** the read returns success, emits no entries, and leaves the diagnostic cleared

#### Scenario: Null visitor rejects an invalid manifest
- **WHEN** a manifest with a structural or dependency error is read with a NULL entry visitor
- **THEN** the read returns the same line-numbered error and diagnostic fields as a read with a visitor and emits no entries

### Requirement: Config error mapping and missing manifest
Read/scan/validate failures SHALL map to a distinct read error, other write failures to a distinct write error, and add on a missing write path to the distinct manifest not-found error. Missing, linked, and non-regular paths SHALL read as empty (linked behavior delegated to config library). Edits SHALL not create `fun.ini`; validation and pre-replacement write failures SHALL leave it byte-identical; post-replacement sync/close failures map to write error once target holds the complete result.

#### Scenario: Add on missing manifest does not create it
- **WHEN** a dependency is added while `fun.ini` is missing
- **THEN** the operation fails with the distinct manifest not-found error (`NOT_FOUND`) and `fun.ini` remains absent

#### Scenario: Update or remove on missing manifest does not create it
- **WHEN** a dependency is updated or removed while `fun.ini` is missing
- **THEN** the operation reports the dependency as missing (`DEPENDENCY_NOT_FOUND`) and `fun.ini` remains absent

#### Scenario: Config read failure maps to distinct read error
- **WHEN** the config library validation pass or classification line scan returns an error, for example a forced scanner failure
- **THEN** the manifest read or edit fails with the distinct read error, visits no entries, and leaves the manifest unchanged

#### Scenario: Enumeration-pass scanner error returns after delivered callbacks
- **WHEN** the third, enumeration line scan of a visitor read fails after earlier entries were delivered, for example when the visitor callback on the first entry of a valid manifest larger than the 4096-byte scanner chunk arms the scanner read seam so the next chunk read fails in the same pass
- **THEN** the read returns the distinct read error after those callbacks with no rollback or callback retraction (the between-passes test hook cannot reach this pass)

#### Scenario: Post-replacement write error maps to write error
- **WHEN** a config writer reports a post-replacement directory-sync, writer source-close, or lazy-handle close failure while applying a valid edit (for example a lazy-handle close failure forced through the config test seam)
- **THEN** the edit returns the distinct write error with a line-0 diagnostic, performs no rollback, and the target already holds the complete add/update/remove result

#### Scenario: Linked manifest path follows config library behavior
- **WHEN** the manifest path is a symbolic link or other reparse point
- **THEN** reads follow the config library's absent-path rule as an empty manifest and config writers report the missing-path error per the library, with no link-specific detection added by the manifest module

#### Scenario: Config write failure is distinct and unchanged
- **WHEN** a dependency is added while the manifest path is a directory or other non-regular target that the config library cannot replace
- **THEN** the add fails with the distinct write error and the target remains unchanged

#### Scenario: Update or remove on non-regular target reports missing dependency
- **WHEN** a dependency is updated or removed while the manifest path is a directory or other non-regular target
- **THEN** validation reads the manifest as empty, the operation reports the dependency as missing, and the target remains unchanged

### Requirement: Key classification
Manifest entries SHALL be classified by exact, case-sensitive key: `name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, and `cpu` are project settings; every other entry key is a dependency. Settings SHALL be enumerated without dependency-spec validation. Dependency entries SHALL expose their raw value, parsed dependency specification, and 1-based line number. Entries SHALL be visited in file order only when the whole manifest is valid.

#### Scenario: Known settings classified as settings
- **WHEN** a manifest contains entries for `name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, and `cpu` with arbitrary non-dependency values
- **THEN** each is classified as a setting and validated without dependency-spec parsing

#### Scenario: Other keys classified as dependencies
- **WHEN** a manifest contains `fundamental = github://owner/repo@v1` on line 3
- **THEN** it is classified as a dependency with raw value, parsed GitHub source specification, and line number 3

#### Scenario: Classification is case-sensitive
- **WHEN** a manifest contains an entry key `Name` with a non-specification value
- **THEN** `Name` is not treated as the `name` setting and is rejected with the invalid-dependency-specification error

#### Scenario: Entries are visited in physical file order
- **WHEN** a valid manifest interleaves settings and dependencies across several physical lines and is read with a visitor
- **THEN** visitor callbacks run in ascending physical line order and each entry exposes its 1-based line number

### Requirement: Structural manifest validation
Before emitting entries, structural validation SHALL reject duplicate keys (at each later occurrence's line), malformed lines including section headers, empty keys, and keys, values, or lines over config INI limits. Blank/comment lines SHALL be accepted. Rejections SHALL carry the 1-based physical line. Structural issues precede classification; failure emits no entries. Config scanners stop at 2 MiB (`CONFIG_INI_MAX_BYTES`) or a NUL byte (NUL-as-EOF); content beyond either bound is unsupported.

#### Scenario: Duplicate key reports later line
- **WHEN** two entries use the same key and the second occurrence is on line 4
- **THEN** validation rejects the manifest with a duplicate-key error at line 4 naming that key

#### Scenario: Section headers are rejected as malformed lines
- **WHEN** a legacy manifest contains `[dependencies]` or `[build]` section header lines
- **THEN** validation rejects the manifest with a line-numbered malformed-line error rather than parsing a section

#### Scenario: Blank and comment lines are accepted
- **WHEN** a manifest contains blank lines and lines starting with `;` or `#`
- **THEN** validation reports no issue for those lines

#### Scenario: Overlong entries are rejected line-numbered
- **WHEN** a manifest contains a key, value, or line exceeding the config INI limits
- **THEN** validation rejects it with the corresponding line-numbered error

#### Scenario: Structural issues take precedence over classification
- **WHEN** a manifest contains both an invalid dependency value and a malformed line
- **THEN** the structural malformed-line error is reported instead of classifying dependencies

#### Scenario: No entries emitted for an invalid manifest
- **WHEN** a read visitor is provided and the manifest fails structural or classification validation
- **THEN** the read returns the error and visits no entries

#### Scenario: Manifest beyond config byte cap is bounded
- **WHEN** a manifest exceeds the config library's 2 MiB total parsed-byte cap
- **THEN** validation and classification parse only bytes within the cap, later entries are not parsed by config scanners, and the no-silent-skip guarantee applies within the cap rather than to bytes past it

#### Scenario: Manifest containing a NUL byte is bounded
- **WHEN** a manifest contains a NUL byte before the 2 MiB cap followed by further entry lines
- **THEN** config scanners treat the NUL as end of input and do not parse entries at or after it, writers preserve bytes after the NUL, and NUL-containing manifests are outside the supported contract without a local probe

### Requirement: Dependency value validation
Every dependency entry value SHALL parse as a valid dependency specification using the shared dependency-specification parser. Invalid values SHALL be rejected with a line-numbered diagnostic naming the entry key and value, never silently skipped, including legacy bare `local`, `local:path`, `local://path`, `git:path`, `git@host:path`, bare paths, unknown or malformed schemes, invalid references or digests, and `latest` outside GitHub sources.

#### Scenario: Legacy bare local rejected
- **WHEN** a flat manifest contains `fundamental = local` on line 3
- **THEN** validation rejects it with a line-numbered invalid-dependency-specification error at line 3 naming `fundamental` and `local`

#### Scenario: Legacy sectioned template fails at header line
- **WHEN** a manifest contains a `[dependencies]` or `[build]` section header and a legacy `fundamental = local` line
- **THEN** validation rejects it with a line-numbered malformed-line error at the section header line before classifying the legacy value

#### Scenario: Legacy schemes and bare paths rejected
- **WHEN** a dependency value is `local:path`, `local://path`, `git:path`, `git@host:repo.git`, `../lib`, `/opt/lib`, or `C:/libs/lib`
- **THEN** each is rejected with a line-numbered invalid-dependency-specification error

#### Scenario: Valid specifications accepted
- **WHEN** dependency values use `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, or `file://` in valid form
- **THEN** each is accepted and its parsed specification is exposed on the dependency entry

#### Scenario: Latest outside GitHub rejected
- **WHEN** a dependency value is `https://host/repo@latest` while another is `github://owner/repo@latest`
- **THEN** the non-GitHub value is rejected line-numbered and the GitHub value is accepted

#### Scenario: Empty dependency value rejected
- **WHEN** a flat manifest contains a dependency line `dep =` whose value is empty
- **THEN** validation rejects it with a line-numbered invalid-dependency-specification error whose diagnostic has `has_key` and `has_value` true with key `dep`, `value_length` 0 and an empty NUL-terminated value copy, and formatting emits `: key 'dep': value ''` before the spec message

### Requirement: Dependency name validation
Dependency keys and requested names SHALL satisfy the shared package name rules (valid UTF-8, 1 to 255 bytes, not `.`/`..`, safe path component, no control bytes, Windows reserved names and `.fun-` prefix rejected, no trailing dot or space) and SHALL be representable as flat `fun.ini` keys (no `=`, CR, or LF; no leading `;` or `#`; no leading or trailing space or tab). Invalid existing keys SHALL fail line-numbered; invalid requested names SHALL fail before editing or rendering.

#### Scenario: Invalid existing dependency name rejected line-numbered
- **WHEN** a manifest contains an invalid dependency key such as `bad/name`, a reserved Windows name, `.`, `..`, a trailing dot, or invalid UTF-8
- **THEN** validation rejects it with a line-numbered invalid-dependency-name error

#### Scenario: Reserved fun prefix rejected
- **WHEN** a dependency key or requested name starts with `.fun-` in any ASCII letter case
- **THEN** it is rejected as an invalid dependency name

#### Scenario: Name length boundaries accepted
- **WHEN** a dependency name is a 1-byte or 255-byte valid UTF-8 package name
- **THEN** it passes name validation on read, edit, and rendering

#### Scenario: Empty or overlong name rejected
- **WHEN** a requested or rendered dependency name is empty or 256 bytes, or an existing dependency key is 256 bytes
- **THEN** it is rejected as an invalid dependency name, line-numbered on read and before editing or rendering

#### Scenario: Invalid requested name fails before edit
- **WHEN** an edit is requested with a name starting with `.fun-` in any ASCII letter case, a Windows reserved base name, a name containing a path separator, a control byte, a trailing dot or space, or invalid UTF-8
- **THEN** the edit fails as an invalid dependency name and the manifest remains unchanged

#### Scenario: INI key representability rejected for edits and rendering
- **WHEN** an edit or render is requested with a name that passes the shared package name rules but is not representable as a flat INI key (for example contains `=`, starts with `;` or `#`, or has a leading space)
- **THEN** the operation fails with the invalid-dependency-name error before editing or writing a template

#### Scenario: Valid names accepted
- **WHEN** a dependency name is a valid UTF-8 package name such as `fundamental`, `.hidden`, or `my-lib`
- **THEN** it passes name validation on read, edit, and rendering

### Requirement: Add dependency
Adding SHALL validate the existing manifest first, then reject an invalid name, a setting name, or an existing dependency name. The specification SHALL be parsed, canonically rendered (lowercase digest), and checked as a storable config value, then one `name = <canonical spec>` line SHALL be appended through the config library with other bytes and ordering identical. Validation/pre-replacement failure SHALL leave it byte-identical; post-replacement errors map per config error mapping.

#### Scenario: Append to LF manifest
- **WHEN** a dependency with a valid name and specification is added to an LF manifest
- **THEN** exactly one `name = <canonical spec>` line with LF is appended and all prior bytes are unchanged

#### Scenario: Append preserves CRLF and dominant line ending
- **WHEN** a dependency is added to a CRLF manifest, including one whose last line has no line ending
- **THEN** the appended line uses CRLF, a missing final line ending is inserted as CRLF, and existing bytes keep their line endings

#### Scenario: Duplicate dependency name rejected
- **WHEN** adding a dependency whose name already exists
- **THEN** the operation fails with the duplicate-dependency error and the manifest is unchanged

#### Scenario: Setting name rejected for add
- **WHEN** adding a dependency whose name matches a known project setting
- **THEN** the operation fails with the setting-name-conflict error and the manifest is unchanged

#### Scenario: Invalid spec or name rejected for add
- **WHEN** adding a dependency with an invalid specification, invalid name (including a non-INI-key name such as `a=b` or `;dep`), unrepresentable value, or overlong value
- **THEN** the operation fails with the corresponding error and the manifest is unchanged

#### Scenario: Invalid existing manifest rejected before add
- **WHEN** adding a dependency to a manifest containing duplicate keys, malformed lines, or an invalid existing dependency
- **THEN** the operation fails with the existing manifest's line-numbered error and the manifest is unchanged

#### Scenario: Add canonicalizes specification
- **WHEN** a dependency is added with an uppercase digest specification
- **THEN** the appended value has the digest normalized to lowercase while other spec bytes are preserved

### Requirement: Update dependency
Updating SHALL validate the manifest and require an existing dependency (settings and absent names rejected). New specs SHALL parse, render canonically, and be storable. Only one line's value SHALL change. Rewritten lines are valid only when preserved formatting keeps them within the limit; lines whose rewritten form exceeds the cap are out-of-contract (value token replaced; next read rejects line-numbered). Pre-replacement failure leaves it unchanged; post-replacement errors map per config.

#### Scenario: CRLF update preserves line ending and other bytes
- **WHEN** an existing dependency line in the middle of a CRLF manifest is updated
- **THEN** only that line's value changes, CRLF is preserved, and every other byte of the file is identical

#### Scenario: Update preserves formatting around the value
- **WHEN** an existing dependency line has leading indentation, spacing around `=`, and trailing spaces or tabs, and the preserved formatting keeps the rewritten line within the config line limit
- **THEN** update keeps that formatting, replaces only the value token, and the manifest re-reads successfully

#### Scenario: Update whose rewritten line exceeds the cap is out-of-contract
- **WHEN** an existing dependency line whose rewritten form would exceed the config line limit (for example a 255-byte name with ` = `, a short old value, and 70 trailing spaces—about 329 bytes as stored—updated to a 2048-byte canonical spec, yielding about 2376 bytes)
- **THEN** the update replaces only the value token, and the next read rejects that line with a line-numbered `LINE_TOO_LONG` structural error

#### Scenario: Update canonicalizes digest
- **WHEN** an existing dependency is updated with a specification containing an uppercase digest
- **THEN** the stored value has the digest normalized to lowercase

#### Scenario: Missing dependency rejected for update
- **WHEN** updating a name that is not an existing dependency
- **THEN** the operation fails with the dependency-not-found error, a line-0 diagnostic carrying the requested name as key, and the manifest is unchanged

#### Scenario: Setting name rejected for update
- **WHEN** updating a name that matches a known project setting
- **THEN** the operation fails with the setting-name-conflict error and the manifest is unchanged

#### Scenario: Invalid update input rejected
- **WHEN** an update supplies an invalid or unrepresentable specification, invalid name (including a non-INI-key name), or overlong value
- **THEN** the operation fails with the corresponding error and the manifest is unchanged

#### Scenario: Invalid existing manifest rejected before update
- **WHEN** updating a dependency in an invalid manifest
- **THEN** the operation fails with the existing manifest's line-numbered error and the manifest is unchanged

### Requirement: Remove dependency
Removing SHALL validate the manifest first and require an existing dependency (settings conflict; absent names are not found). The config library SHALL delete exactly one line with its line ending; an unterminated final line SHALL lose only its own bytes. All other bytes, line endings, comments, blank lines, and line order SHALL stay byte-identical. Validation/pre-replacement failure SHALL leave it byte-identical; post-replacement errors map per config error mapping.

#### Scenario: Remove CRLF dependency line
- **WHEN** an existing dependency line in a CRLF manifest is removed
- **THEN** that line and its CRLF are deleted and every other byte is identical

#### Scenario: Remove unterminated final line
- **WHEN** the removed dependency is the final line and has no line ending
- **THEN** only that line's bytes are removed and preceding bytes are unchanged

#### Scenario: Missing dependency rejected for remove
- **WHEN** removing a name that is not an existing dependency
- **THEN** the operation fails with the dependency-not-found error, a line-0 diagnostic carrying the requested name as key, and the manifest is unchanged

#### Scenario: Setting name rejected for remove
- **WHEN** removing a name that matches a known project setting
- **THEN** the operation fails with the setting-name-conflict error and the manifest is unchanged

#### Scenario: Invalid requested name rejected for remove
- **WHEN** removing a name that is invalid or not representable as a flat INI key
- **THEN** the operation fails with the invalid-dependency-name error and the manifest is unchanged

#### Scenario: Invalid existing manifest rejected before remove
- **WHEN** removing a dependency from an invalid manifest
- **THEN** the operation fails with the existing manifest's line-numbered error and the manifest is unchanged

### Requirement: Initial template rendering
Rendering SHALL be pure, LF-terminated, no section headers: eight settings in order (`name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, `cpu`) as `key = value` lines (empty: `key = ` + LF; non-empty values >=2 bytes starting/ending with `"` use writer quote-wrap), blank line, `; dependencies`, then one canonical `name = <spec>` line per dependency in input order. Reject invalid/duplicate names, setting collisions, and invalid/unrepresentable/overlong specs or values.

#### Scenario: Exact flat template bytes
- **WHEN** the renderer is called with all eight setting values and dependencies including a pinned `github://nebojsa-simic/fundamental@<tag>#sha256=<digest>` line
- **THEN** it produces the eight setting lines in documented order, a blank line, `; dependencies`, and one canonical dependency line per dependency in input order, all LF-terminated with no section headers

#### Scenario: Template with zero dependencies
- **WHEN** the renderer is called with zero dependencies
- **THEN** the output ends after the `; dependencies` LF line

#### Scenario: Template canonicalizes dependency specs
- **WHEN** a dependency specification with an uppercase digest is rendered
- **THEN** the dependency line contains the lowercase canonical digest while other spec bytes are preserved

#### Scenario: Empty setting values rendered
- **WHEN** the renderer is called with one or more setting values that are empty strings
- **THEN** each such line is `key = ` followed by LF and rendering succeeds

#### Scenario: Quoted setting values are quote-wrapped
- **WHEN** the renderer is called with a non-empty setting value of at least two bytes whose first and last bytes are both `"` such as `"foo"`
- **THEN** the rendered line wraps the value in one extra quote pair (`key = ""foo""`) so config reading returns the original value

#### Scenario: Renderer rejects unrepresentable or overlong setting values
- **WHEN** a setting value contains CR or LF, has leading or trailing space or tab when non-empty, or exceeds the config value limit
- **THEN** rendering fails with the invalid-setting-value or value-too-long error, writes no template, and reports that setting's generated line number

#### Scenario: Renderer rejects duplicate dependency name
- **WHEN** two rendered dependencies share the same name
- **THEN** rendering fails with the duplicate-name error

#### Scenario: Renderer rejects setting-name collision
- **WHEN** a rendered dependency uses a name matching a known setting
- **THEN** rendering fails with the setting-name-conflict error

#### Scenario: Renderer rejects invalid names, specs, and values
- **WHEN** rendering receives an invalid dependency name (including empty, 256-byte, `.fun-` prefixed in any ASCII case, Windows reserved base name, non-UTF-8, or non-INI-key names), invalid specification, unrepresentable setting or dependency value, or overlong setting or dependency value
- **THEN** rendering fails with the corresponding error and writes no template

### Requirement: Output buffer contract
Renderer and formatter SHALL not truncate: a NULL-output zero-size query or a buffer below required plus NUL SHALL write nothing, return buffer-too-small, and report required length excluding NUL; success SHALL write a NUL-terminated result and report that length. NULL required arguments or NULL output with nonzero size SHALL return null-argument. Renderer validation/argument failures and formatter NULL-argument failures SHALL write nothing and set `*output_length` to 0 when non-NULL.

#### Scenario: Renderer buffer exact and undersized
- **WHEN** rendering is called with a buffer of exact required size plus NUL and then with a smaller buffer or a NULL-output length query
- **THEN** the exact buffer succeeds and the smaller or query call returns buffer-too-small, writes nothing to the buffer, and reports the required length

#### Scenario: Formatter buffer undersized
- **WHEN** diagnostic formatting is given a buffer smaller than the formatted message plus NUL
- **THEN** it returns buffer-too-small, writes nothing, and reports the required length excluding NUL

#### Scenario: Null required arguments
- **WHEN** a manifest function receives a NULL required argument or the formatter receives NULL diagnostic, output length, or NULL output with nonzero size
- **THEN** it returns the null-argument error

#### Scenario: Null manifest arguments do not access the file
- **WHEN** `fun_manifest_read` receives NULL Config, add or update receives NULL config, name, or spec, or remove receives NULL config or name
- **THEN** the call returns the null-argument error with a line-0 diagnostic, performs no file access, and skips name validation

#### Scenario: Renderer failure resets output length
- **WHEN** rendering is called with a non-NULL output_length holding a stale value and an argument or setting/dependency validation check fails
- **THEN** it returns the corresponding error, writes no output, and sets `*output_length` to 0

#### Scenario: Formatter argument failure resets output length
- **WHEN** diagnostic formatting is called with a non-NULL output_length holding a stale value and NULL diagnostic or NULL output with nonzero size
- **THEN** it returns null-argument, writes no output, and sets `*output_length` to 0

### Requirement: Structured diagnostics
Every result code including success SHALL have a stable, non-empty message; all messages SHALL be pairwise distinct. Operations and render SHALL accept a NULL diagnostic, clear it at entry so stale fields are not retained, and on failure fill it with the result code, the 1-based line number (0 when not line-specific), offending key and value copies only when they fit the fixed arrays (never truncated), and the dependency-spec error when applicable; success SHALL leave the diagnostic cleared.

#### Scenario: Error messages are pairwise distinct
- **WHEN** error messages are requested for every result code including success
- **THEN** every message is non-NULL and non-empty and all messages are pairwise distinct

#### Scenario: Line-numbered diagnostic fields populated
- **WHEN** validation rejects a dependency at line 3 with an invalid specification
- **THEN** the diagnostic holds the error code, line 3, the key, the value, and the dependency-spec error

#### Scenario: Unrepresentable dependency value diagnostic carries canonical value
- **WHEN** an add, update, or render is rejected with the invalid-dependency-value error for a parseable specification whose canonical rendered value is not storable, such as `file:///opt/lib ` with a trailing space
- **THEN** the diagnostic holds that error with `has_key` true and the requested dependency name as key, `has_value` true with the canonical rendered value as value, no spec error, and line 0 for edits or the generated dependency line for rendering

#### Scenario: Successful operation clears diagnostic
- **WHEN** a successful operation is called with a diagnostic previously holding an error
- **THEN** the diagnostic is cleared to success with line 0 and no key, value, or spec error

#### Scenario: Edit-request dependency-not-found diagnostic carries requested key
- **WHEN** an update or remove is requested for a valid name that is not an existing dependency
- **THEN** the diagnostic holds the dependency-not-found error at line 0 with `has_key` true, the requested name as key, `has_value` false, and no spec error

#### Scenario: Failure clears stale diagnostic fields
- **WHEN** a diagnostic holding a prior invalid-dependency-specification error (key, value, and spec error) is passed to a call that fails with a context-free error, such as null-argument or `NOT_FOUND` from adding to a missing manifest
- **THEN** the diagnostic holds the new error and line with `has_key` and `has_value` false, zero key and value lengths, and a cleared spec error

#### Scenario: Renderer diagnostic line numbers
- **WHEN** rendering rejects the second dependency or the third setting with a per-entry validation error
- **THEN** the diagnostic line number is 12 for that dependency (first dependency is line 11) or 3 for that setting

#### Scenario: Overlong diagnostic context is not truncated
- **WHEN** a failure is reported for a supplied key or value whose length exceeds `CONFIG_INI_KEY_MAX` or `CONFIG_INI_VALUE_MAX` (256 or 2048 bytes, such as a 257-byte key or 2049-byte value) and so cannot be copied with its NUL terminator
- **THEN** that field has `has_key` or `has_value` false, its `key_length` or `value_length` holds the full source length (257 or 2049), no truncated copy is stored, and formatting omits that clause

#### Scenario: Null diagnostic is accepted
- **WHEN** a manifest read, add, update, remove, or render operation is called with a NULL diagnostic
- **THEN** the operation returns its normal result code without crashing

### Requirement: Line-numbered diagnostic formatting
Formatting SHALL render `fun.ini:<line>: <message>` for line > 0 and `fun.ini: <message>` for line 0, where `<message>` is the error message. Optional clauses appear in order: `: key '<escaped key>'` when `has_key`, `: value '<escaped value>'` when `has_value`, and `: <spec message>` when error is invalid dependency specification with non-OK `spec_error`. ASCII control bytes below 0x20 and 0x7F in keys/values SHALL be escaped as uppercase `\xNN`; bytes >= 0x80 SHALL be emitted verbatim.

#### Scenario: Line-numbered format includes context
- **WHEN** a diagnostic for an invalid dependency at line 5 with key `fundamental` and value `local` is formatted
- **THEN** the output is `fun.ini:5: ` followed by the distinct error message, then `: key 'fundamental'`, then `: value 'local'`, then `: ` and the dependency-spec message

#### Scenario: Optional clauses follow fixed order
- **WHEN** a diagnostic with a key and no value or spec error (such as a line-0 dependency-not-found edit rejection), or with only a spec error, is formatted
- **THEN** clauses appear only for present fields in the order key, value, spec message, and absent clauses are omitted

#### Scenario: Control bytes escaped in keys and values
- **WHEN** a diagnostic key or value contains control bytes such as 0x01, ESC, or 0x7F and UTF-8 bytes above 0x7F
- **THEN** the formatted output contains `\x01`, `\x1B`, and `\x7F` with uppercase hex, no raw control bytes, and preserves the UTF-8 bytes verbatim

#### Scenario: Non-line error format
- **WHEN** a diagnostic with line number 0 is formatted
- **THEN** the output begins with `fun.ini: ` and contains no colon-delimited line number

#### Scenario: Line-0 diagnostic keeps present context clauses
- **WHEN** an edit-request diagnostic with line number 0 has `has_key` and `has_value` set and a non-OK specification error
- **THEN** the output is `fun.ini: ` followed by the message, then `: key '...'`, `: value '...'`, and `: <spec message>` in that order with no line number

### Requirement: Requested dependency name validation helper

The manifest module SHALL expose a pure validation helper that checks a requested dependency name against the same shared package-name rules and flat INI key representability rules used by manifest edits and rendering. It SHALL return success for a valid name and the same invalid-name or null-argument errors as edits, without reading or writing any file.

#### Scenario: Valid name accepted without file access

- **WHEN** the helper is given a valid name such as `my-lib`, `.hidden`, or a 255-byte valid name with no manifest file present
- **THEN** it returns success and performs no filesystem access

#### Scenario: Invalid or unrepresentable name rejected

- **WHEN** the helper is given an empty name, `.fun-stage`, a Windows reserved name, a name with separators, control bytes, trailing dot or space, invalid UTF-8, or a non-INI-key name such as `a=b` or `;dep`
- **THEN** it returns the invalid-dependency-name error

#### Scenario: Null name rejected

- **WHEN** the helper is given a NULL name
- **THEN** it returns the null-argument error

### Requirement: Add preflight validation helper

The manifest module SHALL expose a preflight operation performing every validation of adding a dependency: manifest read validation, requested name validation, setting-name conflict, duplicate dependency name, specification parse and canonical rendering, value storability and limits, and a final read-only target check on the Config-resolved manifest location. It SHALL write nothing and leave the manifest byte-identical.

#### Scenario: Valid add preflight leaves manifest untouched

- **WHEN** preflight is called for a new valid dependency against a valid regular manifest file
- **THEN** it returns success with a cleared diagnostic, invokes no config writer, and leaves `fun.ini` byte-identical

#### Scenario: Duplicate, setting, or invalid input rejected before install

- **WHEN** preflight is called with an existing dependency name, a setting name, an invalid name, or an invalid, unrepresentable, or overlong specification
- **THEN** it returns the same error and diagnostic as the corresponding add edit failure and leaves `fun.ini` byte-identical

#### Scenario: Invalid manifest rejected

- **WHEN** preflight is called while the manifest is structurally or dependency-invalid
- **THEN** it returns the manifest's line-numbered read error and does not create or modify `fun.ini`

#### Scenario: Missing, linked, or uncaptured manifest target rejected

- **WHEN** preflight is called with a valid name and specification while the Config-resolved `fun.ini` is missing, is a symbolic link or reparse point, or was not captured by Config initialization
- **THEN** it returns the add not-found error with a line-0 diagnostic without invoking a config writer and without creating or modifying any path

#### Scenario: Non-regular manifest target rejected

- **WHEN** preflight is called with a valid name and specification while the Config-resolved `fun.ini` target is a directory or other non-regular entry that is not a link
- **THEN** it returns the manifest write-failure error with a line-0 diagnostic and leaves the target unchanged

#### Scenario: Request validation precedes target probe

- **WHEN** preflight is called with an invalid name or invalid specification while the Config-resolved manifest target is missing or a directory
- **THEN** it returns the name or specification validation error rather than the target error, matching add edit precedence, and modifies nothing

#### Scenario: Null arguments rejected

- **WHEN** preflight is called with a NULL config, name, or specification
- **THEN** it returns the null-argument error with a line-0 diagnostic and performs no file access
