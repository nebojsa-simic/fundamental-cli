## ADDED Requirements

### Requirement: System publishes to GitHub Releases
The release workflow SHALL publish each release as a GitHub Release tagged `vX.Y.Z`.

#### Scenario: Release is created from a tag
- **WHEN** the workflow publishes a release
- **THEN** a GitHub Release exists for tag `vX.Y.Z` with that version's binaries and checksum files attached

#### Scenario: Release is published only when complete
- **WHEN** assets are still being uploaded
- **THEN** the release remains a draft and becomes visible only after all assets are attached

#### Scenario: Version in binary matches the tag
- **WHEN** the `fun-windows-amd64.exe` or `fun-linux-amd64` asset from release `vX.Y.Z` is run with `version`
- **THEN** it prints `fun vX.Y.Z`
