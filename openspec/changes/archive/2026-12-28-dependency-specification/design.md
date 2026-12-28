# Design

## Context

See proposal.md for motivation and specs/dependency-specification/spec.md for the required behavior. The CLI is freestanding C17 built with `-nostdlib`, using the vendored fundamental library types and conventions. Existing CLI modules use caller-owned buffers and explicit integer/enum error results rather than heap allocation or exceptions. The build scripts list all CLI sources explicitly, and unit tests live in per-feature directories under `tests/` with their own platform build scripts.

This slice lands the shared dependency-specification primitive only. Later slices (#3-#7) will consume it for manifest editing, GitHub archive resolution, git resolution, filesystem copying, and commands. The stale `fun-package-manager` change is not amended here.

## Goals / Non-Goals

**Goals:**
- One deterministic parser/renderer for every accepted `fun.ini` dependency value.
- Strict, strict-URL-only scheme recognition with distinct error categories.
- Platform-independent handling of raw paths (relative, absolute, Windows drive, UNC).
- Pure, allocation-free processing with caller-provided output buffers.
- A complete unit-test suite and build-script integration.

**Non-Goals:**
- No network, filesystem, process, git, archive, or digest verification operations.
- No manifest reading/writing, CLI command changes, or `fun.ini` section format changes.
- No resolution of references to immutable commits or release archives.
- No legacy-spec migration or acceptance; legacy forms are rejected.

## Decisions

### 1. Module location and public surface

Add `src/package/spec.c` and `src/package/spec.h`. The module is a pure library with no command dependencies; it is included in both top-level build scripts so the full build compiles and links it even before callers exist.

Proposed types and entry points (names may follow local style but the behavior is binding):

```c
typedef enum {
    FUN_DEP_SPEC_SCHEME_GITHUB,
    FUN_DEP_SPEC_SCHEME_HTTPS,
    FUN_DEP_SPEC_SCHEME_HTTP,
    FUN_DEP_SPEC_SCHEME_SSH,
    FUN_DEP_SPEC_SCHEME_GIT,
    FUN_DEP_SPEC_SCHEME_GIT_FILE,
    FUN_DEP_SPEC_SCHEME_FILE
} FunDepSpecScheme;

typedef enum {
    FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
    FUN_DEP_SPEC_TRANSPORT_GIT,
    FUN_DEP_SPEC_TRANSPORT_FILE
} FunDepSpecTransport;

typedef enum {
    FUN_DEP_SPEC_OK = 0,
    FUN_DEP_SPEC_ERR_NULL_ARGUMENT,
    FUN_DEP_SPEC_ERR_MISSING_SCHEME,
    FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
    FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
    FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
    FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
    FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
    FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE,
    FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
    FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
    FUN_DEP_SPEC_ERR_DIGEST_LENGTH,
    FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS,
    FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL
} FunDepSpecError;

typedef enum {
    FUN_DEP_SPEC_NAME_OK = 0,
    FUN_DEP_SPEC_NAME_NONE,
    FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL,
    FUN_DEP_SPEC_NAME_NULL_ARGUMENT
} FunDepSpecNameResult;

typedef struct {
    FunDepSpecScheme scheme;
    FunDepSpecTransport transport; /* derived from scheme; filled by parse */
    String source;       /* full source slice: scheme + "://" + locator,
                            excluding ref and digest suffixes */
    size_t source_length;
    String ref;          /* slice of input, or NULL when has_ref == 0 */
    size_t ref_length;
    int has_ref;
    char digest[64];     /* normalized lowercase hex, valid when has_digest == 1 */
    int has_digest;
} FunDepSpec;

FunDepSpecError fun_dep_spec_parse(String input, FunDepSpec *out);
FunDepSpecError fun_dep_spec_render(const FunDepSpec *spec, char *output,
                                    size_t output_size, size_t *output_length);
FunDepSpecNameResult fun_dep_spec_default_name(const FunDepSpec *spec,
                                               char *output, size_t output_size,
                                               size_t *output_length);
const char *fun_dep_spec_error_message(FunDepSpecError error);
```

Terminology: **full source slice** (field `source`) means scheme + `://` + locator/payload up to, but excluding, the optional `@ref` and `#sha256=` suffixes. **Payload** means the bytes after `://` before those suffixes. Rendering emits the full source slice, so the scheme is emitted exactly once.

`FunDepSpecTransport` is derived from the scheme by the parser and stored in every successful parse result: `github` maps to `FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE`; `https`, `http`, `ssh`, `git`, and `git+file` map to `FUN_DEP_SPEC_TRANSPORT_GIT`; `file` maps to `FUN_DEP_SPEC_TRANSPORT_FILE`. This lets later slices branch on transport without re-encoding scheme lists. No separate accessor is needed because `transport` is a field of `FunDepSpec`.

The parse result holds slices into the caller's input rather than allocating or copying the locator; callers keep the input buffer alive and unchanged while using the result. The digest is copied into the fixed 64-byte field so rendering does not need to re-validate it. `render` and `default_name` write into caller-provided buffers and return their buffer-too-small result rather than truncating; both calculate the required size plus NUL before writing and emit no partial output on failure.

`FunDepSpecNameResult` semantics are:

- `FUN_DEP_SPEC_NAME_OK`: the name was written NUL-terminated into `output`; `*output_length` is the name length excluding the NUL terminator.
- `FUN_DEP_SPEC_NAME_NONE`: the specification is valid but has no usable default name; nothing is written and `*output_length` is 0.
- `FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL`: a usable name exists but `output_size` is smaller than the name length plus NUL; nothing is written and `*output_length` is the required name length excluding the terminator.
- `FUN_DEP_SPEC_NAME_NULL_ARGUMENT`: `spec` or `output_length` is NULL, or `output` is NULL while `output_size` is greater than 0. (`output == NULL` with `output_size == 0` is allowed for querying the required length: it yields `NONE` or `BUFFER_TOO_SMALL` as appropriate.)

The caller uses the output only when the result is `FUN_DEP_SPEC_NAME_OK`.

Error codes are the enum values listed above. `fun_dep_spec_error_message` returns a non-empty, stable human-readable message for every enum value; the messages are distinct per error code and name the failure category (callers may prefix them with the manifest line or dependency name). `fun_dep_spec_error_message(FUN_DEP_SPEC_OK)` returns a non-empty success message and is distinct from every error message.

Alternatives considered: a parser that returns heap-allocated strings (violates the freestanding/no-allocation convention), a fixed-size struct holding a full copied spec (needs an arbitrary maximum spec length not present in the requirements), and a callback-based diagnostic API (extra complexity with no current consumer).

### 2. Parse pipeline and precedence

The parser applies these steps in order. Precedence is part of the behavior so each bad input maps to exactly one error.

1. **Digest fragment split:** find the first `#` in the whole input. If present, the fragment must begin with `sha256=`. The text after `sha256=` must be exactly 64 bytes (check length first, then characters; 64 bytes with a non-hex character reports invalid characters, while any other length reports invalid length even if it also contains non-hex characters). Accept `[0-9a-fA-F]`; copy lowercase into `digest[64]`. If the fragment does not start with `sha256=`, report invalid digest format. If no `#`, `has_digest` is 0.
2. **Scheme classification:** recognized schemes are matched case-sensitively and only in lowercase: `github`, `https`, `http`, `ssh`, `git`, `git+file`, `file`. Before searching for `://`, apply the Windows drive rule: if the input begins with a single ASCII letter followed by `:`, treat it as a bare Windows drive path and report missing scheme. This rule applies whether the remainder starts with `//`, `/`, `\`, or more path text, so `C:\libs\x`, `C:/libs/x`, `C:libs`, and `C://libs/x` all report missing scheme rather than unknown scheme. Otherwise, find the first `://`; the token before it must be exactly one recognized scheme, otherwise report unknown scheme (empty token reports missing scheme). If no `://` exists, inspect a leading `[A-Za-z][A-Za-z0-9+.-]*:` token (longer than one letter): a recognized lowercase scheme followed by `:` but not `://` reports malformed recognized scheme; any other syntactically scheme-shaped token before `:` (including uppercase schemes and names such as `local`, `ftp`) reports unknown scheme. Inputs with no scheme-shaped prefix (bare paths, `local`, SCP-style `git@host:path`) report missing scheme; empty input also reports missing scheme.
3. **Reference split:** performed on the payload after the scheme and before the digest fragment, using the scheme-specific rule below. A found separator always produces a reference even if empty, which then fails reference validation.
4. **Source structure validation:** enforce non-empty required components for the scheme (GitHub owner/repo with no `@` in either segment, URL authority, local/file path); structural failures report malformed source payload.
5. **Reference validation:** if present, check in this order: zero length -> empty reference; length > 255 bytes -> overlong reference; git check-ref-format-style format -> invalid reference; value exactly `latest` on a non-GitHub scheme -> latest-not-supported. Valid values include `latest` on GitHub.
6. **Success:** fill scheme, derived transport, full source slice, optional ref slice, and optional normalized digest.

Digest parsing runs before scheme classification so `#sha256=` is uniformly accepted on every source kind and so a missing/bad digest is reported even when a later part of the input is also unusual. A `#` anywhere begins a fragment; a literal `#` in a raw path is therefore not representable in this version.

### 3. Scheme-specific payload and `@` split rules

- **`github://`:** payload is `<owner>/<repo>[@<ref>]`. Split at the rightmost `@` in the payload, if any. The remaining source must contain exactly one `/` with non-empty owner and repo, no additional segments, and neither segment may contain `@`. Any `@` left in owner/repo reports malformed source, so `github://owner/repo@v1@v2` is rejected (the rightmost split leaves `repo@v1` in the repo segment). The full source slice includes `github://owner/repo`; the ref slice excludes `@`.
- **`https://`, `http://`, `ssh://`, `git://`:** payload is `<authority>[<path>]` where authority runs from the start of the payload to the first `/` (or end). Authority must be non-empty; if it contains `@`, the userinfo before the last `@` and the host part after the last `@` must both be non-empty. The path portion starts at the first `/` (including that slash) and may be empty. Split at the rightmost `@` within the path portion only; any `@` in authority is userinfo and never a reference separator. This accepts both `ssh://git@host/repo` (no ref) and `ssh://git@host/repo@ref` (locator plus ref), and rejects `https:///user/lib.git` and `ssh://@host/lib` as malformed source.
- **`git+file://`:** payload is `<raw-path>[@<ref>]`. Split at the rightmost `@` in the payload, if any; the raw path must be non-empty. Raw paths preserve all bytes, including `/`, `\`, drive letters, UNC prefixes, and earlier `@` characters. A raw path ending in `@<text>` is therefore always interpreted as a reference suffix; a literal `@` in a local git path is ambiguous under this grammar.
- **`file://`:** payload is `<raw-path>` with no reference split. The raw path must be non-empty; `@` characters are ordinary path bytes.

After the scheme prefix is consumed, raw paths are never re-scanned for schemes, so `file://C:/repo`, `file://C:\repo`, `git+file://\\server\share\repo`, and `file:////server/share/repo` treat drive/UNC text as path content.

### 4. Reference validation rules

References are byte strings of length 1..255 validated with git `check-ref-format`-style rules (without the branch-specific leading-dash restriction). Reject if any of the following holds:

- contains an ASCII control character (0x00-0x1F or 0x7F), space, `~`, `^`, `:`, `?`, `*`, `[`, or `\`;
- contains `..`, contains `@{`, or equals the single character `@`;
- begins or ends with `/`, or contains `//`;
- any `/`-separated component begins with `.` or ends with `.lock`;
- ends with `.`.

This intentionally validates references rather than arbitrary git revision expressions such as `HEAD~1` or range syntax; later resolution slices receive a validated ref/commit string. Full 40- or 64-character commit hashes pass the format rules.

### 5. Raw path and platform independence

The module performs only byte scanning; it never calls filesystem, path canonicalization, or platform path APIs. Both `/` and `\` are accepted as separators when deriving names, on both Windows and Linux. Case, separators, and duplicate separators in the source are preserved verbatim, so parse/render output is host-independent. Windows drive and UNC forms are parsed identically on both platforms.

### 6. Default dependency name derivation

Compute the name from the full source slice (which already excludes ref and digest suffixes):

1. Select the path portion: for `github://`, the repo segment after `owner/`; for git transport URLs, the path portion after the authority; for `git+file://` and `file://`, the whole raw path.
2. Ignore trailing `/` and `\` separators.
3. Take the bytes after the final `/` or `\`. If no bytes remain, or the component is `.`, `..`, or a bare Windows drive designator (`X:`), there is no default name.
4. If the component ends with the case-sensitive suffix `.git`, remove it once. If nothing remains, there is no default name.
5. Otherwise return the remaining component verbatim; do not percent-decode or change case.

Examples: `github://owner/tool@latest` -> `tool`; `https://host/org/my-lib.git@main` -> `my-lib`; `git+file://../local-lib` -> `local-lib`; `file://C:\libs\shared` -> `shared`; `file://../shared/` -> `shared`; `file://repo.git.git` -> `repo.git`; `file://lib.GIT` -> `lib.GIT`; `file:///`, `file://../`, `file://.`, `file://..`, `file://C:/`, `file://C:`, `file://.git` -> none.

### 7. Canonical rendering

Rendering writes `spec->source` (the full source slice: scheme + `://` + locator, excluding reference and digest), then if `has_ref` writes `@` followed by `ref`, then if `has_digest` writes `#sha256=` followed by the 64 lowercase digest bytes, then NUL. Because parsing removes only the suffix markers and preserves the source/ref bytes, every accepted input round-trips byte-for-byte except uppercase digest hex, which renders lowercase. Rendering trusts the parsed struct shape; callers use it on results produced by the parser.

### 8. Tests and build integration

Add a standalone unit test directory `tests/dependency-spec/` with `test.c` and `build-windows-amd64.bat` / `build-linux-amd64.sh` mirroring the existing `tests/lexer` setup (freestanding Windows build using the vendored startup/console/string pieces; Linux gcc build). The test program prints per-case pass/fail results and exits non-zero on any failure.

Test groups cover: every accepted scheme and source kind; transport classification for every scheme (GitHub -> release archive; https/http/ssh/git/git+file -> git; file -> file); refs present/absent/invalid/empty/overlong/255-byte boundary; `latest` on GitHub and rejected elsewhere; digest absent/present/uppercase normalization/invalid length/invalid characters/unsupported fragment/literal `#` in raw paths; every rejected legacy or malformed scheme category with exact error-code assertions (not just failure), including empty input, bare recognized scheme prefixes, Windows drive forms such as `C://libs/x`, and extra `@` in a GitHub payload; Windows drive, UNC, relative and absolute raw paths; default names for each source kind plus unavailable-name cases, bare `C:`, and single/case-sensitive `.git` stripping; default-name result values including success, no-name, buffer-too-small, and null-argument; `fun_dep_spec_error_message` non-empty/distinct message per enum value; buffer-too-small rendering; and round-trip rendering for all forms.

Update `build-windows-amd64.bat` and `build-linux-amd64.sh` to compile `src/package/spec.c`; no change to `test-windows-amd64.bat` or smoke tests is needed because no CLI command uses the module yet.

## Risks / Trade-offs

- **`@` in raw/URL paths remains ambiguous** -> The rightmost `@` after the authority/path split is always the reference separator; this handles the required `ssh://git@host/path@ref` form and keeps authority userinfo intact, but a literal `@` in a local git path or after the last path separator in a git URL must be avoided or will be read as a reference. On `github://`, owner and repo segments reject `@`, so extra `@` text in the payload (or a ref intended to contain `@`) is rejected as malformed source rather than absorbed into the repo. Document this in the module header and tests.
- **`#` in raw paths is treated as a digest fragment** -> Strict fragment parsing keeps one rule across all source kinds; paths containing literal `#` are rejected as invalid digest syntax. Revisit only if a future manifest feature requires escaping.
- **`http://` is unencrypted** -> The parser accepts it as specified but exposes the scheme to later slices; commit/digest pins give integrity, not confidentiality, and later documentation should warn.
- **Digest is accepted on non-GitHub sources but may not be verified** -> The parser records digest presence uniformly; later slices decide whether a digest is semantically required/usable for a source kind without changing the parser contract.
- **Reference validation rejects rev expressions** -> Matches the "reference" grammar in issue #2; `HEAD~1`, ranges, and reflog syntax are intentionally not accepted. If later resolution needs rev expressions, that is a separate spec change.
- **No maximum overall spec length** -> Parsing uses slices and only the digest has a fixed buffer; render/default-name callers control output capacity and get a buffer-too-small error instead of truncation.
- **Build scripts and test harness are explicit source lists** -> Task checklist includes both platform build scripts and the test build scripts; omission would leave the module untested/linked in only one build.

## Migration Plan

No data or runtime migration. This is a new internal module; existing `fun.ini` files are untouched and consuming code is added by later slices. If the module proves wrong, it can be removed from the two build scripts and test directory without affecting existing commands.

## Open Questions

None.
