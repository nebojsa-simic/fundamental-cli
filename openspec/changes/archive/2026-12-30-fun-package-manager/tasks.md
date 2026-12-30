# Tasks

## 1. Dependency specification (#2)

- [x] 1.1 (#2) Implement strict lowercase scheme recognition (`github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, `file://`), three source-kind transports, optional `@<ref>` and `#sha256=` suffix parsing, digest normalization, reference validation (git check-ref-format style, 255-byte cap, `latest` GitHub-only), default-name derivation, and canonical rendering; covers the `dependency-specification` requirements.
- [x] 1.2 (#2) Reject missing schemes, bare paths, SCP-style inputs, legacy prefixes, unknown/uppercase/malformed schemes, invalid references, invalid digests, and non-GitHub `latest` with distinct pure diagnostics in unit tests covering Windows/UNC paths and round-trip rendering; covers the `dependency-specification` requirements.

## 2. Dependency manifest (#3)

- [x] 2.1 (#3) Implement config-library-backed flat manifest reading, structural validation, key classification (eight settings, every other key a dependency), specification/name validation, and 1-based line-numbered diagnostics; covers the `dependency-manifest` manifest-access, flat-classification, and validation requirements.
- [x] 2.2 (#3) Implement one-line add/update/remove through the config library single-key writer and delete support (fundamental#33 for delete, duplicate keys, and line numbers), preserving every other byte and line ending, rejecting duplicate/setting/invalid names, and never creating a missing manifest; covers the `dependency-manifest` edit and duplicate-name/`vendor/<name>` naming requirements.
- [x] 2.3 (#3) Implement the pure flat initial-template renderer (eight settings, blank line, `; dependencies`, canonical dependency lines, LF, no section headers) and structured diagnostics formatting with line numbers and control-byte escaping; covers the `dependency-manifest` renderer and diagnostic-formatting requirements.

## 3. GitHub dependency archive and vendor build generalization (#4)

- [x] 3.1 (#4) Implement the `github://` release-archive installer: latest/tag/commit reference resolution, vendored HTTPS transport with bounded retries and size/decompression caps, digest verification, filtered `arch/`/`include/`/`src/` staged extraction with rollback, and resolved-tag/archive-digest reporting; covers the `github-dependency-archive` requirements.
- [x] 3.2 (#4) Generalize source scanning and build generation to every real `vendor/<name>` directory, skipping `.fun-*` entries, including dot-prefixed dependency directories, adding `-I vendor/<name>/include` on all compile steps and the link command, and using vendor-qualified ISA object names with explicit failure on duplicate paths, overflows, and validation errors; covers the `source-scanning` and `build-generation` requirements.

## 4. Git dependency install (#5)

- [x] 4.1 (#5) Implement the git-transport installer for `https://`, `http://`, `ssh://`, `git://`, and `git+file://`: verbatim raw-path validation, literal-git invocation without shell, reference-to-commit resolution (HEAD, 40-hex commit, tag, branch), fetch verification and export, digest ignoring, filtered staged extraction with cleanup/rollback, and commit reporting; covers the `git-dependency-install` requirements.

## 5. File dependency copy (#6)

- [x] 5.1 (#6) Implement the `file://` filesystem-copy installer: verbatim raw paths (relative, absolute, Windows drive, UNC), byte-for-byte recursive copy with symlink/reparse rejection, name/path validation, staged `vendor/<name>` replacement with rollback, ignored digests, and manifest isolation; covers the `file-dependency-copy` requirements.

## 6. Dependency commands, update, marker, and init (#7)

- [x] 6.1 (#7) Implement installed-state markers at `vendor/<name>/.fun-installed` containing canonical specification bytes with byte-comparison `installed`/`missing`/`mismatch` state; covers the `dependency-install-marker` requirements.
- [x] 6.2 (#7) Implement `fun add`, `fun install`, `fun remove`, and `fun list` with usage/exit/output contracts, pinned specification forms, verification-before-edit ordering, failure aggregation, unbounded dependency iteration, and build manifest isolation; covers the `dependency-commands` requirements.
- [x] 6.3 (#7) Implement no-argument `fun update` GitHub advancement (refreshing tag and digest, skipping git/file, only changed lines change) and named `fun update <name> <reference>` re-pinning with validation and file/`#` reference rejection; covers the `dependency-update` requirements.
- [x] 6.4 (#7) Rewire `fun init` to render the flat manifest with a pinned `github://nebojsa-simic/fundamental@<tag>#sha256=<digest>` line, install fundamental and write its marker before writing the Config-resolved manifest, preserve existing manifests on pre-write failure, and replace legacy sectioned manifests only on success; covers the `project-initialization` requirements.

## 7. Documentation amendment (#8)

- [x] 7.1 (#8) Amend the unstarted `fun-package-manager` change in place (`proposal.md`, `design.md`, `tasks.md`, `specs/**`) for flat `key = spec` lines, strict URL schemes, three source kinds and pinning, `latest` GitHub-only, config-library manifest editing (fundamental#33), duplicate-name rejection, `vendor/<name>` naming, pinned `fun init` and no-argument update advancement, preserved non-goals, and task-to-issue mapping; verify `openspec validate fun-package-manager --strict` passes and that no `specs/` requirement or scenario mentions a section-header literal or the legacy bare form; archive the change with `--skip-specs` without touching main specs or production code.

## 8. Acceptance testing (#9)

- [x] 8.1 (#9) Add published SHA-256 known-answer vectors and an offline acceptance suite covering real digest-mismatch preservation, mixed GitHub/git/file install-and-build, GitHub-only install/build with git unavailable, and spaced paths; verifies the `dependency-specification`, `dependency-manifest`, `github-dependency-archive`, `git-dependency-install`, `file-dependency-copy`, `dependency-commands`, `dependency-update`, `dependency-install-marker`, `project-initialization`, `build-generation`, and `source-scanning` requirements.
- [x] 8.2 (#9) Extend both offline CLI scripts with CRLF manifests, line-numbered invalid values, legacy form rejection, spaced paths, and failure-path manifest/vendor preservation; verifies the command and specification requirements end to end on Windows and Linux.
