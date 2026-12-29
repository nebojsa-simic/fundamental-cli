# dependency-manifest Specification

## ADDED Requirements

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
