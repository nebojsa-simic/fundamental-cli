# Spec Delta

## ADDED Requirements

### Requirement: Build-script version values are allowlisted

Generated, scaffolded, and committed root build scripts SHALL read raw `fun.ini` `version` and first-line `vendor/fundamental/VERSION` values without evaluating shell/batch expansions (including Windows delayed expansion `!VAR!`) or whitespace-tokenizing the value, trim surrounding whitespace/quotes per existing semantics, and accept only 1..255 bytes matching `^[A-Za-z0-9._+/-]+$` before embedding into compiler defines; otherwise substitute `unknown`.

#### Scenario: Safe version values are embedded

- **WHEN** `fun.ini` has `version = 1.2.3-rc.1+build` and `vendor/fundamental/VERSION` first line is `v0.3.1` or a 40-hex commit
- **THEN** generated, scaffolded, and root build scripts define `FUN_VERSION_STRING` and `FUN_FUNDAMENTAL_VERSION_STRING` with those exact safe values and builds succeed

#### Scenario: Malicious dependency VERSION becomes unknown without execution

- **WHEN** `vendor/fundamental/VERSION` first line is `x"&whoami>pwn.txt&`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define `FUN_FUNDAMENTAL_VERSION_STRING` as `unknown`, no command from the value executes and no `pwn.txt` is created, and the `VERSION` file bytes remain verbatim

#### Scenario: Malicious fun.ini version becomes unknown without execution

- **WHEN** `fun.ini` has `version = x"&whoami>pwn.txt&`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define `FUN_VERSION_STRING` as `unknown`, no command from the value executes, and no `pwn.txt` is created

#### Scenario: Delayed-expansion placeholder is not evaluated

- **WHEN** `vendor/fundamental/VERSION` first line or `fun.ini` `version` value is `!SECRET!` and the build environment sets a safe-token-shaped `SECRET` variable (for example `ghs_SuperSecretToken123`)
- **THEN** Windows and Linux generated, scaffolded, and root build scripts treat the raw literal value as disallowed, define the affected macro as `unknown`, and the environment value never appears in compiler arguments or defines

#### Scenario: Embedded whitespace is rejected, not truncated

- **WHEN** a `fun.ini` `version` or `vendor/fundamental/VERSION` value is `a b` (internal whitespace)
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define the affected macro as `unknown`, never the truncated token `a`

#### Scenario: Partial exclamation marks are rejected, not stripped

- **WHEN** a `fun.ini` `version` or `vendor/fundamental/VERSION` value is `a!b`
- **THEN** Windows and Linux generated, scaffolded, and root build scripts define the affected macro as `unknown`, never `ab`

#### Scenario: Absent, empty, or overlong version becomes unknown

- **WHEN** a version value is absent, empty, or longer than 255 bytes
- **THEN** the corresponding `FUN_VERSION_STRING` or `FUN_FUNDAMENTAL_VERSION_STRING` define is `unknown`
