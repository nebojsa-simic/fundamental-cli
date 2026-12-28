## Why

`fun.ini` dependency values need one strict, shared interpretation before any dependency command can read, pin, or render them. Without a pure parser and renderer, later slices would disagree about accepted URL schemes, references, digests, and default names.

## What Changes

- **New**: Pure dependency-specification module that parses and renders `fun.ini` dependency values using strict URL schemes only.
- **New**: Accepted source kinds: `github://<owner>/<repo>`, git transports `https://`, `http://`, `ssh://`, `git://`, local git repositories `git+file://<path>`, and filesystem copies `file://<path>`.
- **New**: Optional `@<ref>` reference pins on git-based sources, validated with git check-ref-format-style rules and a 255-byte limit; `latest` is accepted only for `github://`.
- **New**: Optional `#sha256=<64 hex>` digest pin accepted syntactically on every source kind and normalized to lowercase.
- **New**: Default dependency name derived from the repository or directory name with a trailing `.git` removed.
- **New**: Canonical rendering that round-trips accepted forms.
- **Removed**: No legacy forms: bare paths, `github:owner/repo`, `git@host:path`, `git:...`, `local`, `local:...`, `local://...`, and unknown schemes are rejected with distinct diagnostics.
- **New**: Unit tests covering accepted forms, rejected forms, Windows and UNC paths, digest normalization, default names, and round-trip rendering; build scripts updated for the module and tests.
- **Excluded**: No I/O, network access, archive download, digest verification, git operations, file copying, manifest editing, or CLI commands in this change.

## Capabilities

### New Capabilities

- `dependency-specification`: Parsing, validation, default naming, and canonical rendering of dependency specifications stored in `fun.ini`.

### Modified Capabilities

<!-- No existing capability requirements are modified by this change. -->

## Impact

- **Code**: New pure module `src/package/spec.c` and `src/package/spec.h`, following fundamental library conventions (caller-allocated buffers, no C stdlib, explicit error results).
- **Tests**: New unit-test suite under `tests/dependency-spec/` with Windows and Linux build scripts.
- **Build**: Top-level `build-windows-amd64.bat` and `build-linux-amd64.sh` include the new module source.
- **Dependencies**: Uses only vendored fundamental primitives; no upstream library changes required.
- **Later slices**: Consumed by manifest, resolver, verifier, and command work in issues #3-#7, which remain out of scope here.
