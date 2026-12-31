## ADDED Requirements

### Requirement: Release notes are generated from the merged PR
Each release's notes SHALL be generated from the pull request that produced the released commit, with no manual editing.

#### Scenario: Notes contain the PR
- **WHEN** a release is created for a commit produced by squash-merging a pull request
- **THEN** the release notes contain that pull request's title, number and link

#### Scenario: No unrelated changes listed
- **WHEN** release notes are generated
- **THEN** they list only the pull request for the released commit, not the release bot's `Release vX.Y.Z [skip release]` commit

### Requirement: Breaking changes are highlighted
#### Scenario: Major branch
- **WHEN** the released commit comes from a pull request whose head branch starts with `major/`
- **THEN** the release notes contain a "Breaking changes" section that names the pull request

#### Scenario: Non-major branch
- **WHEN** the released commit comes from any other branch
- **THEN** the release notes contain no "Breaking changes" section
