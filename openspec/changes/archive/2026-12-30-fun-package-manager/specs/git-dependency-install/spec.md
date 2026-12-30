# git-dependency-install Specification

## Purpose

Defines the git transport for `https://`, `http://`, `ssh://`, `git://`, and `git+file://` dependencies: reference-to-commit resolution, git fetch and archive export, filtered staged extraction with rollback, and commit reporting without digest pinning.

## ADDED Requirements

### Requirement: Git transport schemes and executable
The installer SHALL accept git-transport specifications `https://`, `http://`, `ssh://`, `git://`, and `git+file://<raw path>` and reject other transports. `git+file://` SHALL pass its raw path verbatim without decoding or normalization after ASCII, length, and platform path validation. Git SHALL be invoked as the literal executable `git` via the vendored process-spawn API with verbatim arguments and no shell; missing git SHALL fail as git-not-found.

#### Scenario: All git schemes delivered to git
- **WHEN** dependencies with `https://`, `http://`, `ssh://`, `git://`, and `git+file://` sources are installed
- **THEN** git receives the full URL for the first four schemes and the raw path after `git+file://` for the file-backed scheme as single verbatim arguments

#### Scenario: Raw path validation
- **WHEN** a `git+file://` raw path contains non-ASCII bytes, an embedded NUL, begins with `-`, or uses platform-forbidden syntax
- **THEN** install fails with invalid-path or path-too-long before any git command and makes no filesystem changes

#### Scenario: Missing git fails clearly
- **WHEN** git is absent from the environment
- **THEN** installation fails with the distinct git-not-found error without crashing, temporary directories, partial destination, or manifest change

#### Scenario: Non-git transport rejected
- **WHEN** a `github://` or `file://` specification is passed to the git installer
- **THEN** it fails with the unsupported-transport error and makes no filesystem changes

### Requirement: Reference resolution and commit pinning
An absent reference SHALL resolve remote `HEAD` to a commit; an exact 40-hex reference in either case SHALL be a commit pin normalized to lowercase without lookup; any other reference SHALL resolve as a tag (annotated tags peeled), then as a branch, with tags taking precedence. The result SHALL report the lowercase 40-hex commit on success and clear it on failure. Valid digest fields SHALL be ignored without verification and no digest SHALL be recorded.

#### Scenario: Absent reference resolves remote HEAD
- **WHEN** a git dependency with no reference is installed
- **THEN** the remote HEAD commit is resolved and reported as the lowercase 40-hex commit

#### Scenario: Commit pin normalized without lookup
- **WHEN** a git dependency references a 40-hex commit in uppercase or lowercase
- **THEN** the resolved commit is the lowercase 40-hex value and no tag or branch lookup is performed

#### Scenario: Tag and branch resolution report commit
- **WHEN** a git reference names a tag, annotated tag, or branch
- **THEN** it resolves to the peeled target commit or branch commit, reports that lowercase 40-hex commit, and records no tag or branch name

#### Scenario: Mismatching digest does not block install
- **WHEN** a git specification carries a syntactically valid `#sha256=` digest that does not match repository content
- **THEN** the digest is ignored, no digest mismatch occurs, and the install succeeds recording only the resolved commit

### Requirement: Fetch and export
After resolution the installer SHALL fetch the resolved commit shallowly and verify the fetched commit equals it. It SHALL then export through `git archive --format=tar` with line-ending conversion disabled and read and extract the exported tar in-process. Fetch failures fail with the fetch error; export command failures fail with the checkout/archive error.

#### Scenario: Fetch mismatch rejected
- **WHEN** fetching succeeds but the fetched commit differs from the resolved commit
- **THEN** the install fails with the fetch error, performs no extraction, and preserves any existing destination

#### Scenario: Export command failure rejected
- **WHEN** the `git archive` export command fails
- **THEN** the install fails with the checkout/archive error, removes staging, and preserves any existing destination

### Requirement: Staged extraction and cleanup
Only repository-relative `arch/`, `include/`, and `src/` entries SHALL be extracted into staging under `vendor/`; `vendor/<name>` SHALL contain no `.git` directory or temporary files. Any failure SHALL clean staging and temporary files, preserve an existing destination, remove a newly created empty `vendor/`, and never modify `fun.ini`.

#### Scenario: Only selected directories extracted without metadata
- **WHEN** an exported archive contains `arch/`, `include/`, `src/`, `docs/`, and `README.md`
- **THEN** `vendor/<name>` contains only the extracted `arch/`, `include/`, and `src/` entries and no `.git` directory or temporary files

#### Scenario: Failure cleanup and rollback
- **WHEN** staging, fetch, export, extraction, or swap fails
- **THEN** staging and temporary files are removed, an existing `vendor/<name>` is restored byte-for-byte, a newly created empty `vendor/` is removed, and no partial install remains

#### Scenario: Manifest untouched
- **WHEN** a git install succeeds or fails while a `fun.ini` exists
- **THEN** the manifest contents are byte-for-byte unchanged and no manifest is created when absent
