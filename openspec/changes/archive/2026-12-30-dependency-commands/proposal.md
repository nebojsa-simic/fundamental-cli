# Proposal

## Why

The dependency specification, manifest, and per-transport installers exist as library modules, but the CLI still lacks `add`, `install`, `remove`, and `list`, while `update` only re-vendors a hardcoded `local` fundamental and `init` emits the legacy sectioned template. Users cannot declare or maintain pinned GitHub, git, and file dependencies from the command line.

## What Changes

- Add the five dependency commands: `fun add <spec>`, `fun install`, `fun update [<name> <reference>]`, `fun remove <name>`, and `fun list`.
  - `add` validates the specification and manifest, verifies and installs the dependency, records one pinned manifest line, and writes the installed-state marker.
  - `install` installs exactly what the manifest records without rewriting it, reports every dependency failure instead of stopping at the first, and refreshes each marker.
  - `remove` deletes the manifest line and the installed vendor directory, warning without failing when either is absent.
  - `list` reports name, source kind, pinned identity, and installed/missing/mismatch state on stdout, with warnings on stderr.
- Rework `fun update`: with no arguments, advance GitHub dependencies to their newest release and refresh their pinned digest while leaving git and file dependencies untouched; with a name and reference, re-pin one GitHub or git dependency after verification.
- Track installed state with `vendor/<name>/.fun-installed`, containing the canonical installed specification bytes, compared byte-for-byte against the manifest's canonical specification.
- Rewire `fun init` to render the flat pinned manifest with fundamental recorded as a pinned GitHub dependency and install it before writing `fun.ini`.
- Extend the GitHub installer result to report the SHA-256 digest of the downloaded release archive for pinning and digest refresh.
- Add manifest preflight/name-validation helpers so `add` and named edits reject bad names, settings, duplicates, and invalid specifications before any download.

## Capabilities

### New Capabilities

- `dependency-commands`: CLI orchestration, argument validation, stdout/stderr/exit contract, and behavior of `add`, `install`, `remove`, and `list`, including unbounded dependency iteration and build manifest isolation.
- `dependency-update`: no-argument and named `fun update` semantics and pinning rules.
- `dependency-install-marker`: `vendor/<name>/.fun-installed` format, write ordering, and installed/missing/mismatch comparison.
- `project-initialization`: flat pinned `fun.ini` generation and fundamental install ordering/failure behavior during `fun init`.

### Modified Capabilities

- `github-dependency-archive`: installer result now reports the downloaded archive SHA-256 digest, cleared on failure.
- `dependency-manifest`: adds public name-validation and add-preflight helpers that validate without writing.

## Impact

- New shared modules `src/package/marker.{h,c}` and `src/package/dependency.{h,c}`; new commands `cmd_add`, `cmd_install`, `cmd_remove`, `cmd_list`; reworked `cmd_init` and `cmd_update`; registration in `src/main.c`.
- Public header changes: `src/package/github.h` result struct and `src/package/manifest.h` helpers.
- Explicit source lists updated in `build-windows-amd64.bat`, `build-linux-amd64.sh`, and the affected test build scripts.
- New deterministic test suite `tests/dependency-commands/` plus updated GitHub installer tests; existing `build` scanner/generator behavior is unchanged and verified not to write `fun.ini`.
- No vendored fundamental changes, no new INI/JSON parser, and no new platform code outside existing package ops.
