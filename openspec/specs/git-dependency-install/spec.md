# git-dependency-install Specification

## Purpose

Defines the git dependency transport for git-transport specifications (`https://`, `http://`, `ssh://`, `git://`, `git+file://`): reference-to-commit resolution, git CLI fetch and archive export, bounded filtered extraction into `vendor/<name>` with clean rollback-safe replacement, resolved-commit reporting, and dependency-named diagnostics.

## Requirements

### Requirement: Git specification handling
The installer SHALL accept a parsed specification using git transport for `https://`, `http://`, `ssh://`, `git://`, or `git+file://` and a NUL-terminated dependency name. It SHALL reject NULL direct arguments as null-argument, non-git transports as unsupported-transport, malformed or inconsistent fields (including empty payload, inconsistent `has_ref`, and `has_digest` not 0/1) as invalid-specification, and invalid names as invalid-name using shared name validation.

#### Scenario: Valid git specifications accepted
- **WHEN** parsed git-transport specifications for `https://host/lib.git@v1`, `http://host/lib`, `ssh://git@host/lib.git@main`, `git://host/lib.git`, and `git+file://../lib@main` and a valid name are passed to the installer
- **THEN** each is accepted and the caller's locator and optional reference are used without transport rejection

#### Scenario: Non-git transport rejected
- **WHEN** a `github://` or `file://` specification is passed to the git installer
- **THEN** it fails with unsupported-transport and makes no filesystem changes

#### Scenario: Malformed direct specification rejected
- **WHEN** a direct git specification has a NULL source, a source shorter than its scheme prefix or missing that prefix, an empty payload (including `git+file://` with zero raw-path bytes), an inconsistent `has_ref` field (such as `has_ref == 1` with NULL or zero-length ref, or `has_ref == 0` with non-zero `ref_length` in either pointer form), a reference longer than 255 bytes or failing shared reference validation, a `has_digest` value other than 0 or 1, or `has_digest == 1` with a digest that is not 64 lowercase hexadecimal characters (digest bytes are ignored when `has_digest == 0`)
- **THEN** it fails with invalid-specification before any git command or filesystem access

#### Scenario: Null arguments rejected
- **WHEN** the specification, dependency name, result, or required internal seam argument is NULL
- **THEN** the installer fails with null-argument without running git or touching the filesystem

#### Scenario: Invalid dependency name rejected
- **WHEN** the dependency name is empty, `.`, `..`, over 255 bytes, contains a separator or forbidden character, starts with `.fun-` in any ASCII case, or is invalid UTF-8
- **THEN** the installer fails with invalid-name before any git command or filesystem access

### Requirement: Git source schemes and raw paths
Each accepted git scheme SHALL be passed to git unchanged, except `git+file://` SHALL strip the literal prefix and pass its raw path verbatim without decoding or normalization. Relative, absolute, drive-rooted, UNC, and space-containing raw paths or URLs SHALL be delivered as single verbatim arguments.

#### Scenario: All five git schemes delivered
- **WHEN** dependencies with `https://`, `http://`, `ssh://`, `git://`, and `git+file://` sources are installed with injected git operations recording arguments
- **THEN** each git invocation receives the full URL for the first four schemes and the raw path after `git+file://` for the local scheme, each as one argument

#### Scenario: Local raw paths preserved verbatim
- **WHEN** specifications `git+file://../repo dir`, `git+file://C:/work/repo dir`, `git+file://\\server\share\repo dir`, and `git+file://..%20literal/repo` are installed
- **THEN** git receives the exact raw paths `../repo dir`, `C:/work/repo dir`, `\\server\share\repo dir`, and `..%20literal/repo` without percent-decoding or separator rewriting

#### Scenario: Windows drive and UNC raw paths accepted by git
- **WHEN** on Windows a real local repository is installed through a `git+file://` raw path with a drive letter such as `C:/.../repo dir` or an accessible loopback UNC path such as `\\localhost\C$\...\repo dir`
- **THEN** the verbatim raw path is passed to git and resolution, fetch, export, and install succeed

#### Scenario: URL containing spaces delivered verbatim with injected git operations
- **WHEN** a `https://` URL locator contains spaces or shell-significant characters, or a `git+file://` raw path contains platform-valid spaces or metacharacters, and the dependency is installed with injected git operations recording arguments
- **THEN** git receives the locator or raw path as one argument with those bytes unchanged and the injected install succeeds (no real-network success is claimed for arbitrary URL bytes)

### Requirement: Raw path validation
The raw path from `git+file://` SHALL pass validation before any git command. An empty payload is invalid-specification handled by specification validation. A non-empty raw path SHALL be ASCII-only valid UTF-8 (all bytes < 0x80) without embedded NUL, total under 4096 bytes, components at most 255 bytes, and SHALL NOT begin with `-`; failures SHALL be invalid-path or path-too-long with no filesystem changes.

#### Scenario: Invalid raw path rejected
- **WHEN** a non-empty `git+file://` raw path is invalid UTF-8, non-ASCII, contains an embedded NUL, begins with `-`, or exceeds the shared path/component limits
- **THEN** the install fails with invalid-path or path-too-long before any git command and makes no filesystem changes

#### Scenario: Leading-dash raw path rejected
- **WHEN** the raw paths `-repo` or `--upload-pack=evil` are supplied through `git+file://`
- **THEN** each fails with invalid-path before any git command, so git never sees a leading-dash raw path as an option

#### Scenario: Empty local raw payload fails specification validation
- **WHEN** a direct `git+file://` specification has zero raw-path bytes
- **THEN** it fails with invalid-specification rather than invalid-path before any git command and makes no filesystem changes

### Requirement: Platform raw-path rules
On Windows, raw-path validation SHALL reject control bytes below 0x20, characters `< > " | ? *`, colons except a drive-letter colon at index 1 after an ASCII letter, and `\\?\`/`\\?\UNC\`/`\\.\` device prefixes, while allowing drive-rooted paths and not rejecting reserved device names (name validation only). On Linux, backslash and drive-like text are ordinary filename bytes. Failures SHALL be invalid-path or path-too-long.

#### Scenario: Windows forbidden raw-path syntax rejected
- **WHEN** on Windows a non-empty `git+file://` raw path contains a control byte below 0x20, `< > " | ? *`, a non-drive colon, or a `\\?\`, `\\?\UNC\`, or `\\.\` prefix
- **THEN** the install fails with invalid-path before any git command and makes no filesystem changes

#### Scenario: Platform raw-path rules differ deterministically
- **WHEN** the same colon-and-backslash-containing raw path `foo:bar\baz` is supplied on Windows and on Linux with injected git operations
- **THEN** Windows fails with invalid-path before any git command, while Linux accepts it as ordinary filename bytes and delivers `foo:bar\baz` verbatim to injected git operations

### Requirement: ASCII argument constraint
The installer SHALL reject any non-ASCII byte (`>= 0x80`) in URL locators, `git+file://` raw paths, or vendor paths with invalid-path, and in references with invalid-specification, before any git command or filesystem mutation. This keeps argument bytes reliably deliverable on both platforms through the vendored process spawn; no local process or wide-character implementation is added and no non-ASCII argument is silently transcoded.

#### Scenario: Non-ASCII raw path rejected
- **WHEN** `git+file://café/repo` is installed
- **THEN** it fails with invalid-path before any git command and makes no filesystem changes

#### Scenario: Non-ASCII URL locator or vendor path rejected
- **WHEN** a `https://host/café` locator or an injected vendor path containing `café` is used
- **THEN** it fails with invalid-path before any git command and makes no filesystem changes

#### Scenario: Non-ASCII reference rejected
- **WHEN** a git specification carries a reference containing non-ASCII UTF-8 bytes such as `café`
- **THEN** it fails with invalid-specification before any git command and makes no filesystem changes

### Requirement: Locator length and command-line limits
The installer SHALL reject a URL locator of 4096 or more bytes with path-too-long before any git command. A 4095-byte locator SHALL pass validation and its argv is delivered verbatim only where platform command-line limits permit. On platforms enforcing a total command-line size limit (Windows 4096 bytes), a spawn failure caused by an overlong command line SHALL fail with the current phase error (reference-resolution, fetch, or checkout/archive) without truncation or partial install.

#### Scenario: URL locator at length cap accepted
- **WHEN** a 4095-byte `https://` locator for a commit pin is installed with injected git operations
- **THEN** validation accepts the locator and the injected fetch receives the full 4095-byte locator verbatim (real Windows spawn may instead fail with the documented phase error for an overlong command line, never validation rejection or truncation)

#### Scenario: Oversized URL locator rejected before git
- **WHEN** a `https://` locator is 4096 bytes or longer
- **THEN** the install fails with path-too-long before any git command and makes no filesystem changes

#### Scenario: Overlong command line fails with phase error
- **WHEN** a git command cannot be spawned because the platform command-line limit is exceeded (or injected operations return the corresponding process-level I/O failure)
- **THEN** the install fails with the current phase error (reference-resolution, fetch, or checkout/archive), never truncates the command line, and leaves no partial install

### Requirement: Digest fields ignored
Valid digest fields on git specifications SHALL be ignored without verification, and no digest SHALL be recorded in the result. Invalid digest syntax or direct-structure inconsistency SHALL still fail as invalid-specification. A valid digest that does not match repository content SHALL NOT cause failure. When `has_digest == 0`, digest buffer contents SHALL be ignored.

#### Scenario: Mismatching digest does not block install
- **WHEN** a git specification with a syntactically valid `#sha256=` digest whose value does not match repository content is installed
- **THEN** the digest is not checked, no digest mismatch error occurs, and the install succeeds using the resolved commit

#### Scenario: Absent digest accepted
- **WHEN** a git specification without a digest is installed
- **THEN** the install succeeds and the result records only the resolved commit

#### Scenario: Digest contents ignored when absent
- **WHEN** a direct git specification has `has_digest == 0` and arbitrary non-zero digest bytes
- **THEN** it is accepted as having no digest, the bytes are ignored, and the install succeeds without digest verification or recording

#### Scenario: Malformed digest field rejected
- **WHEN** a direct git specification sets `has_digest` to a value other than 0 or 1, or sets `has_digest == 1` with a digest that is not 64 lowercase hexadecimal characters
- **THEN** it fails with invalid-specification before any git command, even though valid digests are never verified

### Requirement: Path validation order
Within the path-validation stage, module non-ASCII/leading-dash checks SHALL return invalid-path first; shared rules SHALL then report path-too-long for length >=4096 before platform syntax invalid-path. This covers URL locators, raw paths, vendor, destination, staging, backup, and maximum module-composed temp children.

#### Scenario: Module path checks precede shared length checks
- **WHEN** a raw path, URL locator, or vendor path is both 4096+ bytes and module-invalid (non-ASCII or leading-dash raw path), or an oversized raw path has Windows forbidden syntax but no module defect
- **THEN** module-invalid cases fail invalid-path, shared-rule-only oversized syntax fails path-too-long, and no git command or filesystem mutation occurs

### Requirement: Validation precedence and destination checks
Before any git command, validation SHALL apply in order: null-argument, unsupported-transport, invalid-specification, invalid-name, path validation, then destination checks. Path validation is one stage for invalid-path/path-too-long covering URL locators, raw paths, vendor, destination, staging, backup, and maximum module-composed temp children. Non-directory vendor/destination entries SHALL fail invalid-destination without staging.

#### Scenario: Validation order is deterministic
- **WHEN** an input has multiple defects, such as a non-git transport with invalid name, an invalid name with a non-directory destination, or an oversized path with invalid platform syntax
- **THEN** stages apply in the stated order, path defects follow the stated intra-stage order, and no git command or filesystem mutation occurs

#### Scenario: Vendor or destination not a real directory
- **WHEN** `vendor` or `vendor/<name>` exists as a regular file, symlink, reparse point, or other non-directory entry
- **THEN** the install fails with invalid-destination before any git command, leaves that entry untouched, and no staging directory remains

#### Scenario: Destination checked before resolution runs git
- **WHEN** a valid git specification is installed while `vendor`, or a regular-file/symlink/reparse `vendor/<name>` destination, is a non-directory entry and injected git operations would record invocations
- **THEN** the install fails with invalid-destination and no git operation is invoked

#### Scenario: Oversized path rejected before mutation
- **WHEN** a composed vendor, destination, staging, backup, or maximum module-composed temp child path (`<staging>/.fun-git/export.tar`) would be 4096 or more bytes or contain a component over 255 UTF-8 bytes
- **THEN** the install fails with path-too-long before creating directories or running git

#### Scenario: Git-internal path overflow fails with phase error
- **WHEN** staging is near the path limit so a git-created internal path such as `<work>/.git/objects/xx/<38hex>` exceeds the platform path limit after module-composed paths passed prevalidation
- **THEN** the install fails with the current git phase error, removes staging and any newly created vendor, and leaves no partial destination

### Requirement: Git reference resolution
An absent reference SHALL resolve remote `HEAD` to its commit. A reference of exactly 40 hexadecimal characters in either case SHALL be a commit pin normalized to lowercase without reference lookup. Any other reference SHALL resolve as tag `refs/tags/<ref>` first, peeling annotated tags to the target commit, then as branch `refs/heads/<ref>`. A missing reference SHALL fail with the reference-resolution error even when a query exits successfully.

#### Scenario: Absent reference resolves remote HEAD
- **WHEN** a git dependency with no reference is installed
- **THEN** the remote `HEAD` commit is resolved and reported as the install's commit hash

#### Scenario: Commit pin normalized and not looked up
- **WHEN** a git dependency references a 40-hex commit in lowercase or uppercase
- **THEN** the resolved commit is the lowercase 40-hex value and no tag or branch lookup is performed

#### Scenario: Tag resolution peels annotated tags
- **WHEN** a reference names a lightweight tag or an annotated tag
- **THEN** a lightweight tag resolves to its commit and an annotated tag resolves to its peeled target commit

#### Scenario: Branch resolution and tag precedence
- **WHEN** a reference exists as a branch but not a tag, or exists as both a tag and a branch
- **THEN** a branch-only reference resolves to the branch commit and a tag-and-branch reference resolves to the tag's commit

#### Scenario: Missing reference is a resolution error
- **WHEN** a reference matches neither a tag nor a branch and the resolution command exits successfully with empty output
- **THEN** the install fails with the reference-resolution error and makes no filesystem changes

#### Scenario: Non-hex 40-character reference resolved as name
- **WHEN** a 40-character reference contains a non-hexadecimal character
- **THEN** it is not treated as a commit pin and is resolved as a tag first, then a branch

### Requirement: Resolved commit reporting
On success the result SHALL contain the resolved commit as a lowercase 40-hexadecimal NUL-terminated value for absent-reference, tag, branch, and commit-pin installs. Branch and tag references SHALL be recorded as their commit hash, never the moving name. On any failure the result commit SHALL be cleared to empty.

#### Scenario: Tag and branch installs report commit hash
- **WHEN** a tag or branch install succeeds in a repository whose ref points at commit `0123456789abcdef0123456789abcdef01234567`
- **THEN** the result reports that lowercase 40-hex commit hash, not the tag or branch name

#### Scenario: Commit pin install reports normalized hash
- **WHEN** a commit-pin install succeeds with uppercase 40-hex input
- **THEN** the result reports the lowercase commit hash

#### Scenario: Failed install clears result commit
- **WHEN** an install fails during validation, resolution, fetch, export, archive reading, extraction, or swap
- **THEN** the result commit is empty

### Requirement: Git executable availability and invocation
The installer SHALL invoke the literal executable `git` through the vendored process-spawn API without a shell and SHALL spawn no child process other than git. On Linux resolution uses `PATH`; on Windows `CreateProcessA` checks the current/project directory before `PATH` (documented residual: a project-local `git.exe` could launch). Missing git SHALL fail with the distinct git-not-found error without crashing, temporary directories, partial destination, or manifest change.

#### Scenario: Missing git fails clearly
- **WHEN** git is absent from the environment or injected git operations report git-not-found
- **THEN** installation fails with the git-not-found error, does not crash, and leaves `vendor/` and any existing destination unchanged

#### Scenario: Windows executable search order is documented residual
- **WHEN** on Windows the process-spawn API invokes literal `git`
- **THEN** arguments are passed without a shell, and the documented platform search order (current/project directory before `PATH`) is the accepted residual rather than a claim of `PATH`-only resolution

#### Scenario: Arguments are not shell-interpreted
- **WHEN** a URL locator or temporary path contains spaces, quotes, or shell metacharacters valid for that platform path/URL, and references use only characters allowed by shared reference validation
- **THEN** git receives each argument verbatim without shell expansion or word splitting and the install operates on the literal value

#### Scenario: Only git is spawned
- **WHEN** module sources and headers are audited for process-spawn calls other than the fundamental process API used for literal `git`, or for shell/command invocations
- **THEN** no shell invocation or other child process target exists in the module

### Requirement: Fetch and exact-commit export
After resolution the installer SHALL fetch the resolved selector with shallow depth and SHALL verify that the fetched commit equals the resolved commit before export. A fetch failure or fetched-commit mismatch SHALL fail with the fetch error. Export SHALL archive the verified commit with host line-ending conversion disabled, and an export command failure SHALL fail with the checkout/archive error.

#### Scenario: Fetch mismatch rejected
- **WHEN** fetching succeeds but the fetched commit differs from the resolved commit
- **THEN** the install fails with the fetch error, performs no extraction, and leaves `vendor/` and any existing destination unchanged

#### Scenario: Fetch and export command failures
- **WHEN** the fetch command fails or the archive command fails
- **THEN** the install fails with the fetch error or checkout/archive error respectively, with no partial install

#### Scenario: Host line-ending configuration does not alter bytes
- **WHEN** the host/global or repository-local git configuration sets `core.autocrlf=true` and a repository without line-ending-converting `.gitattributes` contains a text file with LF line endings
- **THEN** the installed file bytes match the repository commit content with LF unchanged

### Requirement: Filtered archive extraction and archive bounds
The exported tar SHALL be read in-process without top-level folder stripping and extracted only for repository-relative paths beginning `arch/`, `include/`, or `src/`; other entries SHALL be ignored, symlinks and special entries skipped, and unsafe selected paths rejected as invalid-archive. Exported archives exceeding the 256 MiB cap SHALL fail archive-too-large before extraction; malformed tar or extractor failure SHALL fail archive-invalid; unreadable exports SHALL fail I/O.

#### Scenario: Only selected directories extracted
- **WHEN** the exported archive contains `arch/`, `include/`, `src/`, `docs/`, and `README.md`
- **THEN** `vendor/<name>` contains the extracted `arch/`, `include/`, and `src/` entries with their repository-relative paths, the installer-written `VERSION` file, and the other entries ignored

#### Scenario: Symlinks and special entries skipped
- **WHEN** the exported archive contains a symlink or other non-regular, non-directory entry under a selected prefix
- **THEN** extraction skips that entry and creates no symlink or special entry

#### Scenario: Selected unsafe path rejected
- **WHEN** a selected archive entry contains parent traversal escaping staging such as `src/../../evil`
- **THEN** extraction fails with archive-invalid, staging is removed, and any existing destination is unchanged

#### Scenario: Traversal outside selected prefixes ignored
- **WHEN** an archive entry outside `arch/`, `include/`, and `src/` contains parent traversal such as `../evil`
- **THEN** the filter ignores it, nothing is written outside staging, and the install proceeds with selected entries

#### Scenario: Archive over size cap rejected
- **WHEN** the exported archive size exceeds the configured archive cap, tested with a small injected cap or a bounded real fixture
- **THEN** the install fails with archive-too-large before tar parsing or extraction and leaves `vendor/` unchanged

#### Scenario: Missing or unreadable export fails I/O
- **WHEN** the archive command reports success but the exported tar file is missing or cannot be opened or read
- **THEN** the install fails with I/O, removes staging, and preserves any existing destination

#### Scenario: Malformed archive rejected
- **WHEN** the exported bytes are not a valid tar archive or the extractor fails
- **THEN** the install fails with archive-invalid, removes staging, and preserves any existing destination

### Requirement: Staged temporary workspace and clean installed tree
Installation SHALL create its temporary git repository and exported tar only inside the hidden staging directory `vendor/.fun-stage-...` and SHALL remove them after extraction. The final installed `vendor/<name>` SHALL contain no `.git` metadata, no temporary archive, and no other temporary files.

#### Scenario: Installed directory has no git metadata
- **WHEN** any tag, branch, commit-pin, or absent-reference dependency installs successfully
- **THEN** the `vendor/<name>` tree contains the extracted `arch/`, `include/`, and `src/` entries, the installer-written `VERSION` file, and no `.git` directory, git file, staging artifact, or exported tar

#### Scenario: Temporary files removed before swap
- **WHEN** extraction succeeds and staging is swapped into `vendor/<name>`
- **THEN** the temporary git repository and exported tar no longer exist in `vendor/`, the destination, or staging

#### Scenario: Windows git temporary repository removed
- **WHEN** on Windows a real git install succeeds or fails after creating a temporary repository containing read-only git loose objects inside staging
- **THEN** cleanup clears read-only attributes, removes the temporary repository and staging, and leaves no `.git` or temporary files

#### Scenario: Replace existing destination
- **WHEN** `vendor/<name>` is an existing real directory and the new git install succeeds
- **THEN** `vendor/<name>` contains the new tree, files unique to the old tree are gone, no staging directory remains, and the old backup is removed when best-effort backup deletion succeeds

#### Scenario: Backup deletion failure after successful swap
- **WHEN** the new destination installs successfully but deleting the old `.fun-backup-<h>-<n>` backup fails
- **THEN** the install reports success with the new destination present and the leftover backup remains recognizable under its `.fun-backup-<h>-<n>` name

### Requirement: Failure cleanup and rollback
On any failure during resolution, staging/vendor/work creation, git init, fetch, export, archive reading, extraction, temp-work removal, or swap, installation SHALL preserve an existing destination byte-for-byte, leave an absent destination absent, remove staging and temporary git files, and remove a newly created empty `vendor/`. Swap rollback SHALL follow shared semantics: failed restore returns rollback-failed with the old tree at `.fun-backup-...`; no failure reports success.

#### Scenario: Failed checkout leaves no temporary directories
- **WHEN** staging/vendor/work creation, git init, fetch, commit verification, export, archive reading, extraction, or temp-work removal fails after staging/vendor creation
- **THEN** staging and all temporary git files are removed, any existing destination is intact, a newly created empty `vendor/` is removed, and the error category for the failed step is returned

#### Scenario: Failure with newly created vendor removes it
- **WHEN** a git install fails after creating `vendor/` where it did not exist
- **THEN** staging is removed and the newly created empty `vendor/` directory is removed

#### Scenario: Controlled swap failure rolls back
- **WHEN** moving staging to `vendor/<name>` fails after the old destination moved to backup
- **THEN** the backup is restored as `vendor/<name>`, staging is removed, and the failure error is returned

#### Scenario: Rollback failure preserves recognizable backup
- **WHEN** moving staging to `vendor/<name>` fails and restoring the backup also fails
- **THEN** the install returns rollback-failed, the old tree remains at its `.fun-backup-<h>-<n>` path, and staging cleanup is attempted

#### Scenario: Cleanup failure does not report success
- **WHEN** an operation has already failed and its subsequent staging cleanup also fails
- **THEN** the returned result is an error (I/O except a failed rollback still reports rollback-failed), never success

### Requirement: Manifest untouched
The git installer SHALL NOT read, create, modify, or delete `fun.ini` or any dependency manifest, and SHALL NOT require a manifest to exist. Success and failure SHALL leave any existing manifest byte-for-byte unchanged and SHALL NOT create one when absent.

#### Scenario: Failure preserves manifest
- **WHEN** a git install fails at any stage while a `fun.ini` exists
- **THEN** the manifest contents are byte-for-byte unchanged

#### Scenario: Success does not create manifest
- **WHEN** a git install succeeds in a directory without `fun.ini`
- **THEN** no manifest is created and no existing manifest is modified

### Requirement: Result codes and error messages
The installer SHALL provide distinct result codes for success and for null-argument, invalid-specification, unsupported-transport, invalid-name, invalid-path, path-too-long, invalid-destination, buffer-too-small, git-not-found, reference-resolution, fetch, checkout/archive, archive-too-large, archive-invalid, I/O, out-of-memory, and rollback-failed failures. Every code including success SHALL have a stable, non-empty, pairwise-distinct message.

#### Scenario: Message for every result code
- **WHEN** messages are requested for every result code including success
- **THEN** each message is non-empty and all messages are pairwise distinct

#### Scenario: Invalid reference diagnostic names dependency
- **WHEN** installation of dependency `mylib` fails to resolve a missing reference
- **THEN** the error category is reference-resolution and the formatted diagnostic names `mylib`

### Requirement: Dependency-named diagnostics
Diagnostic formatting SHALL accept an error, dependency name, and output buffer. NULL name or output SHALL return null-argument without writing. A zero or too-small buffer SHALL return buffer-too-small without writing a truncated message. Otherwise it SHALL write a NUL-terminated message naming the dependency, escaping ASCII control bytes below 0x20 and 0x7F as `\xNN` and emitting valid UTF-8 bytes at or above 0x80 verbatim.

#### Scenario: Null diagnostic arguments rejected
- **WHEN** diagnostic formatting is called with a NULL dependency name or NULL output buffer
- **THEN** it returns null-argument and performs no write

#### Scenario: Zero-sized or too-small diagnostic buffer
- **WHEN** diagnostic formatting is called with buffer size zero or a buffer smaller than the message plus terminator
- **THEN** it returns buffer-too-small and writes no bytes

#### Scenario: Control bytes escaped and UTF-8 preserved
- **WHEN** the dependency name contains ASCII control bytes such as `0x01`, CR, or `0x7F`, or valid non-ASCII UTF-8 such as `café`
- **THEN** control bytes are escaped as `\xNN` with uppercase hex in the diagnostic while valid UTF-8 bytes are emitted verbatim

### Requirement: Platform parity
Windows and Linux SHALL exhibit identical observable behavior and error categories for equivalent valid inputs, including validation precedence, scheme and raw-path handling, reference resolution, commit reporting, archive bounds, extraction filtering, staging cleanup, rollback, and diagnostics.

#### Scenario: Validation and resolution error parity
- **WHEN** equivalent malformed specifications, invalid names, missing references, and injected git-not-found failures are supplied on Windows and on Linux
- **THEN** both platforms return the same error categories and leave `vendor/` and existing destinations unchanged

#### Scenario: Extraction and swap parity
- **WHEN** the same filtered archive fixture is installed over an existing destination on Windows and on Linux and a controlled swap failure is injected
- **THEN** both platforms extract the same filtered tree without `.git` metadata and restore the old destination on swap failure
