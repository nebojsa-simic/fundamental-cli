## ADDED Requirements

### Requirement: Users can install via curl
The README SHALL provide copyable one-line commands that download the latest release binary into the current directory, renamed to `fun`.

#### Scenario: Install on Windows
- **WHEN** the user runs the Windows command in a directory of their choice
- **THEN** `curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-windows-amd64.exe -o fun.exe` leaves a runnable `fun.exe` in that directory

#### Scenario: Install on Linux
- **WHEN** the user runs the Linux command in a directory of their choice
- **THEN** `curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-linux-amd64 -o fun && chmod +x fun` leaves a runnable `fun` in that directory

#### Scenario: Pin a version
- **WHEN** the user wants a specific release
- **THEN** the README shows the tagged URL form (`releases/download/vX.Y.Z/<asset>`) for the same commands

### Requirement: Checksum verification is documented
The README SHALL show how to compare the downloaded file's SHA-256 digest with the released `.sha256` file on Windows (`Get-FileHash`) and Linux (`sha256sum`).

#### Scenario: Optional verification
- **WHEN** the user wants to verify a download
- **THEN** the README shows how to compare the file's SHA-256 digest with the released `.sha256` file on Windows (`Get-FileHash`) and Linux (`sha256sum`)

### Requirement: Coding agents get copyable instructions
The README SHALL contain a copyable plain-text block addressed to coding agents that tells them how to install, verify and use `fun`.

#### Scenario: Agent installs and scaffolds
- **WHEN** the block is given to a coding agent on a fresh machine
- **THEN** it contains everything needed to download `fun` into the current directory, verify the checksum, and run `fun init`, `fun build` and `fun test`

#### Scenario: Block is copyable
- **WHEN** the README is rendered
- **THEN** the block is a single fenced code block that can be copied without including README prose
