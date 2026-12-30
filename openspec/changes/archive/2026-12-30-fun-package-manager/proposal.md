# Proposal

## Why

Fundamental CLI projects manage dependencies declared as flat `key = spec` lines in `fun.ini`: GitHub release archives, git transports, and filesystem copies installed under `vendor/<name>` and pinned to a tag with an archive digest or to a commit. The dependency system tracked by epic #1 (#2-#7, #9) is implemented and specified in the main specs, but this unstarted change still describes the obsolete section-based design (`[dependencies]` headers, shorthand formats, legacy `local` and path forms, and git clone without digest pinning). Issue #8 ("Documentation: amend fun-package-manager for flat lines and pinning") requires the change artifacts to document the implemented behavior accurately without changing production code.

## What Changes

- **Documentation only**: amend `proposal.md`, `design.md`, `tasks.md`, and `specs/**` of the unstarted `fun-package-manager` change in place; no production code, `README.md`, `AGENTS.md`, repository-root `fun.ini`, or main specs are edited.
- **Flat manifest**: dependencies are flat `key = spec` lines in `fun.ini`; no `[dependencies]` section is required or described. Known project settings are classified by key; every other key is a dependency. Section header lines, malformed lines, and duplicate keys are rejected with 1-based line-numbered errors.
- **Strict URL schemes**: only `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, and `file://` are accepted. Legacy forms — bare `local`, `local:`, `local://`, `git:`, SCP-style `git@host:path`, bare filesystem paths, unknown or malformed schemes — are rejected with distinct diagnostics (line-numbered in a manifest).
- **Three source kinds and pinning**: `github://` uses the GitHub release-archive transport and is pinned to `@<tag>#sha256=<archive digest>` or a lowercase 40-hex commit pin `@<40-hex commit>#sha256=<archive digest>`; git transports use git and are pinned to an immutable lowercase 40-hex commit with any supplied digest ignored; `file://` is a filesystem copy with no pinning.
- **Specification forms**: optional `@<ref>` and `#sha256=<64 hex>` suffixes; reference validation uses git check-ref-format-style rules with a 255-byte cap; `latest` is valid only for `github://`; default names derive from the final path component with one case-sensitive `.git` removed.
- **Manifest editing through the config library**: reading, validation, classification, and one-line add/update/remove go through the fundamental config library, using fundamental#33 delete, duplicate-key, and line-number support; only the affected line changes and every other byte is preserved. Duplicate dependency names are rejected, and installs use the `vendor/<name>` directory naming rule.
- **Commands and init/update**: `fun add`, `fun install`, `fun update [<name> <reference>]`, `fun remove`, and `fun list`; `fun build` never writes the manifest. `fun init` writes fundamental as a pinned `github://nebojsa-simic/fundamental@<tag>#sha256=<digest>` line; no-argument `fun update` advances it like any GitHub dependency.
- **Vendor build generalization**: source scanning and build generation include every real `vendor/<name>` directory.
- **Non-goals preserved**: no transitive dependencies, no version ranges, no central registry.

## Capabilities

All 11 capabilities below already exist as main specs under `openspec/specs/` and are documented here for reference only; none is a new or modified capability. The `specs/` files in this change restate the implemented main-spec behavior as documentation for this doc-only change and are not synced into the main specs (the change is archived with `--skip-specs`), so archiving does not add duplicate capability requirements.

### Existing Capabilities (documented for reference)

- `dependency-specification`: strict schemes, source kinds, suffixes, reference validation, digest normalization, default names, canonical rendering.
- `dependency-manifest`: flat manifest reading and classification through the config library, one-line edits, duplicate-name rejection, rendering, line-numbered diagnostics.
- `github-dependency-archive`: GitHub release-archive transport, reference resolution, digest verification, staged filtered extraction, rollback, archive-digest reporting.
- `git-dependency-install`: git transport install with commit resolution and export, clean staged extraction, no digest pinning.
- `file-dependency-copy`: filesystem copy install for `file://` sources with raw paths, validation, staged replacement, and rollback.
- `dependency-commands`: `add`, `install`, `remove`, and `list` orchestration, output/exit contract, verification-before-edit ordering, build manifest isolation.
- `dependency-update`: no-argument GitHub advancement and named re-pinning of one GitHub or git dependency.
- `dependency-install-marker`: `vendor/<name>/.fun-installed` canonical-bytes marker and installed/missing/mismatch state.
- `project-initialization`: flat pinned initial manifest and fundamental install-before-write behavior of `fun init`.
- `build-generation`: generated build scripts include `-I vendor/<name>/include` for every installed vendor dependency, with vendor-qualified ISA object names and explicit overflow failures.
- `source-scanning`: scans `src/` and `arch/` of every real vendor directory, skipping `.fun-*` internal entries and failing explicitly on listing or capacity overflow.

### New Capabilities

None.

### Modified Capabilities

None.

## Impact

- **Artifacts**: `openspec/changes/fun-package-manager/{proposal.md,design.md,tasks.md}` and the capability specs under `openspec/changes/fun-package-manager/specs/` are rewritten; obsolete capability directories (`dependency-parsing`, `git-resolution`, `local-resolution`, `vendor-management`, `ini-dependencies`, `version-checkout`, `dependency-removal`) are removed.
- **Code/commands/config**: no changes; the implemented behavior already lives in `src/package/*`, `src/commands/cmd_*.c`, `src/build/generator.c`, and the main specs.
- **Tooling**: `openspec validate fun-package-manager --strict` must pass; the change is documentation-only and will be archived with `--skip-specs` without rewriting main specs.
- **Unchanged**: `README.md`, `AGENTS.md`, repository-root `fun.ini`, production code, and `openspec/specs/**`.
