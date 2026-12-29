# Spec Delta

## MODIFIED Requirements

### Requirement: Dependency name validation
Names SHALL be validated before any filesystem change. Names SHALL be valid UTF-8, 1 to 255 bytes and one safe path component on both platforms: reject `.`, `..`, separators, embedded control bytes 0x01-0x1F, 0x7F, Windows-forbidden `<>:"|?*`, trailing dot or space, and Windows reserved device names; `.fun-` names ignoring ASCII case are reserved and rejected. Invalid UTF-8 SHALL fail with the invalid-name error on both platforms; valid names are stored verbatim without decoding or case folding.

#### Scenario: Empty or dot names rejected
- **WHEN** the dependency name is empty, `.`, or `..`
- **THEN** the operation fails with the invalid-name error and makes no filesystem changes

#### Scenario: Separators and drive colon rejected
- **WHEN** the dependency name is `a/b`, `a\b`, `a:b`, or `C:foo`
- **THEN** the operation fails with the invalid-name error and creates nothing

#### Scenario: Forbidden characters and control bytes rejected
- **WHEN** the dependency name contains any of `<`, `>`, `:`, `"`, `|`, `?`, `*`, any byte 0x01-0x1F, or 0x7F
- **THEN** the operation fails with the invalid-name error

#### Scenario: Trailing dot or space rejected
- **WHEN** the dependency name ends with `.` or a space
- **THEN** the operation fails with the invalid-name error

#### Scenario: Windows reserved device names rejected
- **WHEN** the dependency name or its portion before the first dot is a case-insensitive Windows reserved name such as `CON`, `con.txt`, `PRN`, `AUX`, `NUL`, `COM1`, `LPT9.log`, `CONIN$`, or `CONOUT$`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux

#### Scenario: Valid names accepted including Unicode
- **WHEN** the dependency name is `shared`, `my-lib`, `.hidden`, `name.with.dots`, `café`, `日本語`, or a valid 255-byte name
- **THEN** name validation accepts it on both platforms

#### Scenario: Invalid UTF-8 name rejected on both platforms
- **WHEN** the dependency name contains malformed UTF-8 such as `0xC0 0xAF`, a lone `0x80`, or truncated `0xE2 0x82`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux

#### Scenario: Overlong name rejected
- **WHEN** the dependency name is 256 bytes or longer
- **THEN** the operation fails with the invalid-name error

#### Scenario: Reserved .fun- prefix rejected
- **WHEN** the dependency name starts with `.fun-` in any ASCII letter case, such as `.fun-lib`, `.fun-stage-x`, or `.Fun-test`
- **THEN** the operation fails with the invalid-name error on both Windows and Linux and makes no filesystem changes, while `.hidden` remains valid
