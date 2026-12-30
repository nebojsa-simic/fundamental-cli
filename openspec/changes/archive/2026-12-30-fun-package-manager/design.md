# Design

## Context

This change is a documentation-only amendment of the unstarted `fun-package-manager` change for issue #8 (sub-issue of epic #1). The dependency system is already implemented by issues #2-#7 and covered by acceptance tests from issue #9; the authoritative implemented behavior is recorded in the main specs (`openspec/specs/`) and the archived changes (`2026-12-28-dependency-specification`, `2026-12-29-dependency-manifest`, `2026-12-29-github-dependency-archive`, `2026-12-29-git-dependency-install`, `2026-12-28-file-dependency-copy`, `2026-12-30-dependency-commands`, `2026-12-30-dependency-acceptance-tests`). The old text of this change described a section-based `[dependencies]` design with shorthand formats, legacy `local` values, bare paths, and git clone without digest pinning; all of that was superseded by the implemented flat-manifest design and is removed here.

The issue mapping for this change is fixed: #2 dependency specification, #3 manifest, #4 GitHub archive transport and vendor build generalization, #5 git transport, #6 file copy, #7 commands (including update, remove, list, init, marker), #8 this documentation amendment, #9 acceptance testing.

**Evidence used (read-only):**

- `src/package/spec.h` / `spec.c`: seven strict schemes, transport classification, reference rules (255-byte cap, `latest` GitHub-only), digest normalization, default-name derivation.
- `src/package/manifest.h` / `manifest.c`: config-library-backed read/validate/classify/edit, line-numbered diagnostics, flat template renderer.
- `src/package/github.h` / `github.c`: release-archive transport, resolved tag and archive SHA-256 result.
- `src/package/git.h` / `git.c`: git transport install, commit result, digest ignored.
- `src/package/copy.h` / `copy.c`: `file://` raw-path copy and staged install.
- `src/package/marker.h` / `marker.c`: `.fun-installed` marker and state comparison.
- `src/package/dependency.h` / `dependency.c`: command orchestration, update, init dependency stage.
- `src/commands/cmd_{add,install,remove,list,update,init}.h` and `src/main.c`: command registration and delegation.
- `src/build/generator.c` and `arch/build/*/generator.c`: multi-vendor scanning and build-script includes.
- Main specs: `dependency-specification`, `dependency-manifest`, `dependency-commands`, `dependency-update`, `github-dependency-archive`, `git-dependency-install`, `file-dependency-copy`, `dependency-install-marker`, `project-initialization`, `build-generation`, `source-scanning`.

## Goals / Non-Goals

**Goals:**

- Make the change artifacts describe the implemented flat manifest, strict URL schemes, three source kinds, and pinning rules accurately.
- Record manifest editing through the config library (with fundamental#33 delete, duplicate-key, and line-number support), duplicate-name rejection, and the `vendor/<name>` naming rule.
- Keep every requirement accurate to the implemented main specs with no contradictions, and make every task traceable to exactly one epic sub-issue #2-#9.
- Preserve the non-goals: no transitive dependencies, no version ranges, no central registry.
- Keep the change documentation-only; `openspec validate fun-package-manager --strict` passes and the change is archived with `--skip-specs`.

**Non-Goals:**

- No transitive dependency resolution (direct dependencies only).
- No version ranges or automatic version resolution; references are exact tags, branches, or commit pins specified by the user.
- No central package registry (distributed model like Go modules; git/GitHub/filesystem sources are authoritative).
- No production code, `README.md`, `AGENTS.md`, repository-root `fun.ini`, or main-spec edits.
- No new dependency features or new behavior beyond what the main specs and code already implement.

## Decisions

### Decision 1: Flat `key = spec` manifest lines; no section headers

Dependencies live in `fun.ini` as flat `key = value` lines alongside the eight project settings (`name`, `version`, `description`, `entry`, `output`, `standard`, `flags`, `cpu`). Every key other than those eight settings is a dependency whose value must parse as a dependency specification. There is no `[dependencies]` section: the config library's flat INI scanner classifies keys, and any section header line is rejected as a malformed line with a 1-based line number (main spec `dependency-manifest` structural validation; archived #3 and #7). The old sectioned design from this change is removed rather than kept as a compatibility path.

**Alternative considered:** keep a sectioned section parser. Rejected because the config library and implemented manifest module are flat-only, and section headers are explicit line-numbered errors; documenting a section would contradict the main specs and code.

### Decision 2: Strict URL schemes and the three source kinds

Only seven lowercase schemes are accepted: `github://`, `https://`, `http://`, `ssh://`, `git://`, `git+file://`, and `file://`. Missing schemes, bare filesystem paths, SCP-style `git@host:path`, legacy prefixes (`local`, `local:`, `local://`, `git:`, and the like), uppercase schemes, unknown schemes, and recognized schemes not followed by `//` are rejected with distinct diagnostics (missing-scheme, unknown-scheme, malformed-scheme, or malformed-source as applicable). In a manifest, these become line-numbered invalid-dependency-specification diagnostics naming the key and value (main spec `dependency-specification` and `dependency-manifest`; archived #2/#3/#9).

Source kinds map to transport, pinning, and installer as follows:

| Scheme(s) | Source kind / transport | Pinning recorded in `fun.ini` | Digest handling | Installer |
|---|---|---|---|---|
| `github://` | GitHub release archive | `@<resolved tag>` (or lowercase 40-hex commit reference) plus `#sha256=<archive digest>` | Optional input `#sha256=` verified against downloaded compressed archive; computed digest always reported and recorded when pinning | `src/package/github.c` via vendored HTTPS stack, no git process |
| `https://`, `http://`, `ssh://`, `git://`, `git+file://` | git transport | `@<lowercase 40-hex resolved commit>` | Syntactically valid `#sha256=` accepted by the parser but ignored without verification; no digest recorded | `src/package/git.c` via literal `git` executable and process-spawn API |
| `file://` | filesystem copy | none (canonical input specification unchanged; `@` is a path byte, no reference) | Optional `#sha256=` accepted syntactically but ignored; no verification or pinning | `src/package/copy.c` raw-path recursive copy |

The parser accepts an optional `#sha256=<64 hex>` on every source kind and normalizes valid hex to lowercase (`spec.h`/`spec.c`). The difference between source kinds is what the installers and commands do with it: GitHub carries the archive digest as a pin, git carries the commit as a pin and drops digests, file carries no pin (main specs `github-dependency-archive`, `git-dependency-install`, `file-dependency-copy`, `dependency-commands`, `dependency-update`).

### Decision 3: Reference and digest rules

- `@<ref>` is split at the scheme-specific rightmost `@`: the whole payload for `github://` and `git+file://`, the path portion (never the authority/userinfo) for `https://`, `http://`, `ssh://`, and `git://`; `file://` never splits a reference.
- References are validated with git check-ref-format-style rules and a 255-byte cap; empty, invalid-format, and overlong references produce distinct diagnostics.
- `latest` is accepted only for `github://` sources; for other source kinds that accept references it fails with the latest-not-supported error; the literal path `latest` in a `file://` source is a path, not a reference.
- `#` always begins a digest fragment: `#sha256=` followed by exactly 64 hexadecimal characters, normalized to lowercase; invalid length, invalid characters, and any other `#` fragment (including literal `#` in raw paths) are rejected.
- Default dependency name is the final path component after ignoring trailing `/` and `\`, with one case-sensitive trailing `.git` removed; no name is available for missing final components, `.`, `..`, bare Windows drive designators, or when stripping the suffix leaves nothing. Processing is pure and platform-identical (main spec `dependency-specification`; `src/package/spec.c`).

### Decision 4: Manifest edited through the config library (fundamental#33)

All reads, validation, classification, and edits go through a caller-initialized fundamental `Config` for application `fun` at `{exe_dir}/fun.ini`; the manifest module introduces no INI parser, line splitter, or path lookup rule. Delete of a line and, when present, its line ending, duplicate-key rejection at the later occurrence's line, and 1-based physical line numbers rely on the config library support delivered for fundamental#33 (fundamental config INI APIs `fun_config_validate_ini`, `fun_config_for_each_ini_line`, `fun_config_set_ini`, `fun_config_remove_ini`). `fun_manifest_add_dependency` appends exactly one `name = <canonical spec>` line, `fun_manifest_update_dependency` replaces only the value token of one line, and `fun_manifest_remove_dependency` deletes exactly one line and, when present, its ending (exposed to users as `fun add`, `fun update`, and `fun remove`); all other bytes — settings, comments, blank lines, spacing, ordering, and LF/CRLF endings — stay byte-identical. Edits never create a missing manifest; validation and pre-replacement failures leave it byte-identical; a post-replacement write error may leave the complete edit on disk under the documented manifest contract (main spec `dependency-manifest`; archived #3).

The initial `fun.ini` is produced by the pure manifest renderer: eight settings in documented order, a blank line, `; dependencies`, one canonical dependency line per dependency, LF endings, no section headers (main spec `dependency-manifest` initial template rendering).

### Decision 5: Duplicate-name rejection and `vendor/<name>`

Dependency keys are unique names. Structural validation rejects duplicate keys at the later line; add and rendering reject a duplicate dependency name, a name matching a project setting, and invalid names; update/remove reject setting names and absent dependencies. Names follow the shared package rules (valid UTF-8, 1 to 255 bytes, one safe path component, no control bytes, no Windows reserved names, no trailing dot or space, `.fun-` prefix reserved case-insensitively) plus flat INI key representability (main spec `dependency-manifest`; `src/package/copy.c` name validation).

Each dependency is installed into exactly one directory named by its validated dependency name: `vendor/<name>` (or the configured vendor root in `fun_dependency_*` / installer `_at` seams). Installers stage inside `vendor/` and swap into `vendor/<name>` only after complete success; no two dependencies share a name or directory, and no symlink or reparse point is created at `vendor/<name>` (main specs `file-dependency-copy`, `github-dependency-archive`, `git-dependency-install`; `src/package/copy.c`, `github.c`, `git.c`).

### Decision 6: Build generator and source scanning generalization

Because more than `fundamental` can live under `vendor/`, source scanning discovers `src/` and `arch/` from every real directory under `vendor/` using the existing platform/ISA rules, skipping non-directory entries and names starting `.fun-` (ASCII case-insensitive) while including dot-prefixed dependency names such as `.hidden`. Build generation adds `-I vendor/<name>/include` for every installed vendor directory on every compile step (including ISA steps) and the final link command, uses vendor-qualified unique ISA object names (`build/math_vendor_<name>_<isa>_<stem>.o`), detects duplicate object paths, rejects unsupported vendor directory names, and fails explicitly rather than truncating on listing or capacity overflow (main specs `source-scanning` and `build-generation`; archived #4).

### Decision 7: Commands, init, update, and marker behavior

- Registered commands: `fun add <spec>`, `fun install`, `fun update [<name> <reference>]`, `fun remove <name>`, and `fun list`. Success exits 0; usage, specification/name, manifest, install, marker, and removal failures exit 1; normal output goes to stdout and errors/warnings to stderr (main spec `dependency-commands`).
- `add` runs manifest/name/setting/duplicate/specification/target preflight before any installer, then verifies and installs, writes the marker, and appends one pinned manifest line. `install` installs exactly the recorded dependencies in order without changing `fun.ini`, continues after failures, and reports each failure. `remove` deletes the line and real vendor directory, warning without failing when absent. `list` prints `<name>\t<kind>\t<identity>\t<state>` rows in manifest order (main spec `dependency-commands`).
- Pinning is applied after verification: GitHub records `@<resolved tag>` (or lowercase 40-hex commit) plus `#sha256=<lowercase archive digest>`; git records `@<lowercase 40-hex commit>` without digest; file records the canonical input unchanged (main spec `dependency-commands` pinned specification forms).
- `fun update` with no arguments advances GitHub dependencies to their newest release, refreshing the tag and archive digest and updating only changed lines, and skips git and file dependencies; `fun update <name> <reference>` re-pins one GitHub or git dependency after validation and verification, rejects file dependencies, and rejects references containing `#` (main spec `dependency-update`).
- `fun init` renders the flat manifest with `fundamental = github://nebojsa-simic/fundamental@<resolved tag>#sha256=<archive digest>`, installs fundamental and writes its marker before writing the Config-resolved manifest, and leaves an existing manifest byte-identical on pre-write failure. The initialized fundamental line is a normal GitHub dependency line and is advanced by no-argument `fun update` (main spec `project-initialization`; archived #7).
- Installed state is recorded in `vendor/<name>/.fun-installed` containing the exact canonical specification bytes (no newline or NUL, 1 to 2048 bytes), written after successful installation and compared byte-for-byte to derive `installed`, `missing`, or `mismatch` without parsing (main spec `dependency-install-marker`).
- `fun build` reads the manifest through config getters and leaves `fun.ini` byte-identical; it never writes dependencies or markers (main spec `dependency-commands`; archived #7).

### Decision 8: Specification layout, duplicate status, and traceability

All 11 capabilities documented by this change already exist in `openspec/specs/`: `dependency-specification` (#2), `dependency-manifest` (#3), `github-dependency-archive` (#4), `git-dependency-install` (#5), `file-dependency-copy` (#6), `dependency-commands` (#7), `dependency-update` (#7), `dependency-install-marker` (#7), `project-initialization` (#7), `build-generation` (#4), and `source-scanning` (#4). None is a new or modified capability; the change's `specs/**` files restate the implemented main-spec behavior as documentation for this doc-only change. Because OpenSpec delta files require `## ADDED Requirements`/`## MODIFIED Requirements` headers, the change specs structurally use `## ADDED Requirements` with non-colliding documentation-only requirement headings (renamed relative to main-spec headings so `openspec validate --strict` reports no duplicate-header collisions). These files are NOT intended to merge into main specs (their requirements duplicate existing capabilities under documentation headings) and are not synced: the change is archived with `--skip-specs`, leaving `openspec/specs/**` untouched. The obsolete capability directories (`dependency-parsing`, `git-resolution`, `local-resolution`, `vendor-management`, `ini-dependencies`, `version-checkout`, `dependency-removal`) are removed. `tasks.md` maps one task group per epic sub-issue #2-#9, every bullet cites its sub-issue, and every capability/requirement is covered by a task citing the owning issue. Issue #9 is test coverage only and adds no product capability; its task verifies the acceptance suite and CLI cases. Issue #8 is this documentation amendment.

## Risks / Trade-offs

- **[No transitive dependencies]** → Direct dependencies only; documented as a non-goal, can be added later.
- **[No version ranges]** → Users specify exact tags, branches, or commit pins; commands record immutable pins (GitHub tag plus digest, git commit) so installs are reproducible.
- **[No central registry]** → Distributed model like Go modules; GitHub, git, and filesystem sources are authoritative with no registry infrastructure.
- **[Git required for git-transport dependencies]** → Only `https://`, `http://`, `ssh://`, `git://`, and `git+file://` need the `git` executable; `github://` and `file://` install without git. Missing git fails with a distinct git-not-found error.
- **[Docs-only change could drift from main specs]** → Requirements are written from the implemented main specs and code evidence above; `openspec validate fun-package-manager --strict` and the issue #8 grep acceptance check guard the amendment, and the change is archived with `--skip-specs` so main specs are not rewritten.

## Open Questions

None.
