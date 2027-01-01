## ADDED Requirements

### Requirement: Release notes are generated from the merged PR
When the released commit was produced by a merged pull request, each release's notes SHALL be generated from that pull request, with no manual editing. PR titles and no-PR commit subjects SHALL be emitted as literal text (control characters normalized to spaces, Markdown metacharacters backslash-escaped) so they cannot inject headings, links, HTML or extra sections.

#### Scenario: Notes contain the PR
- **WHEN** a release is created for a commit produced by squash-merging a pull request
- **THEN** the release notes contain that pull request's title, number and link

#### Scenario: Markdown in PR title renders literally
- **WHEN** a release is created for a pull request whose title contains Markdown link/image syntax, HTML tags, backticks or newlines
- **THEN** the notes contain the title as literal escaped text with no injected link, HTML or heading, and the "Breaking changes" section still appears only for `major/*` branches

#### Scenario: No unrelated changes listed
- **WHEN** a release is created for a commit produced by merging a pull request
- **THEN** the release notes list only that pull request, not the release bot's `Release vX.Y.Z [skip release]` commit

### Requirement: Breaking changes are highlighted
Release notes SHALL include a "Breaking changes" section naming the pull request when the released commit comes from a `major/*` branch, and SHALL NOT include that section for any other branch.

#### Scenario: Major branch
- **WHEN** the released commit comes from a pull request whose head branch starts with `major/`
- **THEN** the release notes contain a "Breaking changes" section that names the pull request

#### Scenario: Non-major branch
- **WHEN** the released commit comes from any other branch
- **THEN** the release notes contain no "Breaking changes" section

### Requirement: Notes fall back to the released commit without a pull request
When the released commit has no associated pull request, release notes SHALL use the released commit's subject (emitted as literal escaped text the same way as PR titles) and 7-character short SHA with its commit link, and SHALL NOT use the release bot's `Release vX.Y.Z [skip release]` commit.

#### Scenario: Commit without a pull request
- **WHEN** a release is created for a commit with no associated pull request
- **THEN** the release notes contain the released commit's subject rendered as literal escaped text and 7-character short SHA with its commit link, never the bot's `Release vX.Y.Z [skip release]` commit
