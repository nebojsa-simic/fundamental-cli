# Design

## Context

See `proposal.md` - Why and `specs/git-dependency-install/spec.md` for required behavior. The CLI is freestanding C17 built with `-nostdlib` using vendored fundamental conventions (no C stdlib, explicit error results, caller-allocated buffers, no `#ifdef`/runtime platform branches in shared code outside `arch/`).

This slice consumes the existing `src/package/spec.h` parser (`FUN_DEP_SPEC_TRANSPORT_GIT` for `https://`, `http://`, `ssh://`, `git://`, `git+file://`), reuses the copy module helpers declared in `src/package/copy_internal.h` (shared name validation with `.fun-` reservation, composed path validation, vendor/destination checks, exclusive vendor creation/cleanup, staging candidate creation, swap/rollback, cleanup), and uses the existing `spec_internal.h` shared reference validator for direct specification checks. It follows the GitHub package module pattern (`src/package/github.h`, `github_internal.h`, `github.c`).

Binding spike evidence (run outside the repo in temp dirs; cleaned up; Windows git `2.56.1.windows.1`, WSL Linux git `2.48.1`):

1. `git ls-remote <url> refs/heads/feature/x` prints `<40-hex>\t<ref>` and exits 0.
2. `git ls-remote <url> refs/heads/<missing>` prints nothing and exits 0; missing references must be detected by parsing output, not exit status.
3. Annotated tag: `git ls-remote <url> "refs/tags/v1-ann^{}"` prints the peeled commit line `<40-hex>\trefs/tags/v1-ann^{}`; the pattern `refs/tags/v1-ann*` returned both the tag object and peeled commit lines.
4. `git fetch --depth 1 origin HEAD` -> `FETCH_HEAD^{commit}` is the default branch tip; `origin refs/heads/feature/x` -> branch commit; `origin refs/tags/v1-ann` -> `FETCH_HEAD^{commit}` is the peeled commit; `origin <non-tip-sha>` exits 0; `ls-remote` plus fetch against GitHub `https://github.com/nebojsa-simic/fundamental` tag `v0.2.0` returned and fetched peeled commit `f0a5170a73e086ac666522af041983ff21ebdf73`.
5. `git archive --format=tar --output=<path> FETCH_HEAD` exits 0 and `tar -tf` lists repo-relative entries (`README.md`, `include/`, `include/a.h`, `src/`, `src/a.c`, ...), no top-level prefix and no `.git`.
6. Temp repo paths containing spaces (`repo dir`) worked for `ls-remote`, fetch, and archive.
7. Direct fetch without an `origin` remote and without `-C` (uses cwd unchanged plus `--git-dir`): from project cwd, `git init --quiet vendor/.fun-stage-x/.fun-git`, then `git --git-dir=vendor/.fun-stage-x/.fun-git/.git fetch --quiet --depth 1 "../repo dir" HEAD` exited 0 on Windows and Linux, `rev-parse --verify --quiet FETCH_HEAD^{commit}` matched the fixture HEAD, and `git --git-dir=<work>/.git -c core.autocrlf=false archive --format=tar --output=<work>/export.tar FETCH_HEAD` exited 0 (10240-byte tar). The relative raw URL resolved against the project cwd and the relative `--output` path resolved against the project cwd; no `-C` was used.
8. Raw `git+file://` path forms on Windows all succeeded verbatim with spaces: relative `repo dir` and `.\repo dir`, drive-rooted `C:/Users/.../repo dir`, UNC backslash `\\localhost\C$\...\repo dir`, and UNC forward `//localhost/C$/.../repo dir`; `ls-remote`, direct `--git-dir` fetch, and archive all exited 0 and matched HEAD. On Linux, relative `../repo dir` and absolute `/tmp/.../repo dir` both worked verbatim for `ls-remote`, direct fetch with relative `--git-dir`, and relative-output archive. Raw paths need no normalization.
9. `fun_process_spawn` is already implemented and linked in both the CLI build scripts and existing test suite build scripts; Windows and Linux process backends report `ERROR_CODE_PROCESS_NOT_FOUND` when the executable is missing. It delivers each `args[i]` verbatim as one argument (quote-safe for spaces) and does not invoke a shell, but its guarantee is byte-exact only for ASCII and characters representable in the active Windows ANSI code page (`process.h` declares Windows non-ASCII conversion out of scope; Windows uses `CreateProcessA`); non-ASCII argument bytes are therefore rejected by this module rather than silently transcoded. Windows `CreateProcessA` also searches the current/project directory before `PATH` (documented residual: a project-local `git.exe` could be launched), and `ProcessSpawnOptions.environment` is unimplemented so `GIT_TERMINAL_PROMPT` cannot be set.
10. `fun_archive_extract` accepts `map_path == NULL` (uses the entry path unchanged), filters before unsafe-path validation, skips non-regular/non-directory entries, and validates selected entries for traversal; `fun_file_open`/`fun_file_size_of`/`fun_file_read_whole`/`fun_file_close` are shared fundamental file APIs cross-platform and their arch sources are already linked by the CLI and existing test build scripts. These return `AsyncResult` values that may be `ASYNC_PENDING` with `NO_ERROR` until awaited (Windows `fileRead` returns pending for non-empty reads), so every call MUST be awaited with `fun_async_await_result(..., -1)` (or equivalent) and any returned error including timeout mapped to `IO`.
11. Windows git writes loose object files (for example `.git/objects/xx/<sha>`) with `ReadOnly|Archive` attributes. `fun_package_arch_remove_tree` in `arch/package/windows-amd64/copy.c` calls `DeleteFileW` without clearing `FILE_ATTRIBUTE_READONLY` (confirmed by code inspection and reviewer local Windows git 2.56.1 verification), so every real Windows git install would fail at work removal and failure cleanup would leave `.fun-git`/staging. The Windows backend must clear `FILE_ATTRIBUTE_READONLY` recursively on regular files and directories before deletion; this changes shared cleanup behavior for copy/GitHub/git and requires regression checks of the existing copy/GitHub suites.
12. Windows process spawn enforces a 4096-byte total command-line capacity (`WIN_PROCESS_COMMAND_LINE_CAPACITY`), well below the 4095-byte URL locator cap combined with command arguments; spawn failure returns `ERROR_CODE_BUFFER_TOO_SMALL` before starting a child. The default ops maps it to `IO`, and the installer maps phase `IO` to that phase's category without truncation; the spec states this residual command-line limit explicitly.
13. Option termination spikes (Windows git 2.56.1): `git ls-remote --quiet -- <url> HEAD` exit 0; `git --git-dir=<work>/.git fetch --quiet --depth 1 -- <url> HEAD` exit 0 with `rev-parse FETCH_HEAD^{commit}` matching HEAD; `git init --quiet -- <work>` exit 0 including work path starting `-vendor/.stage3/.fun-git` (without `--`, `git init` parsed `-vendor` as unknown switch `v` exit 129); `git --git-dir=-vendor/.stage3/.fun-git/.git -c core.autocrlf=false archive --format=tar --output=-vendor/.stage3/.fun-git/export.tar FETCH_HEAD` exit 0 (fixed `FETCH_HEAD` positional and option=value paths). `git ls-remote -- -repo HEAD` still fails with `fatal: strange pathname '-repo' blocked` even with `--`, so raw paths beginning `-` are rejected by the module as `INVALID_PATH` before git; `--` is used for every user-controlled positional repository/work argument.
14. Valid UTF-8 non-ASCII raw paths/URLs/vendor paths/references (for example `git+file://café/repo`) cannot be delivered reliably on Windows through `CreateProcessA` ANSI command lines; the chosen coherent rule is to reject bytes `>= 0x80` before any git command (`INVALID_PATH` for URL locator/raw path/vendor path, `INVALID_SPEC` for reference) on both platforms, with no local wide-char process implementation.

## Goals / Non-Goals

**Goals:**
- Install git-transport dependencies into `vendor/<name>` from `https://`, `http://`, `ssh://`, `git://`, `git+file://` using literal `git` through the vendored process-spawn API (Linux `PATH`; Windows `CreateProcessA` search order documented), with unambiguous reference-to-commit resolution and resolved-commit reporting.
- Use only `fun_process_spawn` for child processes, no shell, quiet commands, `--` option termination for user-controlled positionals, and reject leading-dash raw paths or non-ASCII argument bytes before git; keep temporary git repo and tar inside hidden staging and leave no `.git` or temporary files in the installed tree.
- Preserve project cwd for every git command so relative raw paths and relative staging/output paths resolve consistently; use `--git-dir=<work>/.git` rather than `-C`.
- Size-bounded in-process tar extraction of only repo-relative `arch/`, `include/`, `src/` via fundamental archive APIs, with shared staged swap/rollback/cleanup semantics and manifest isolation.
- Deterministic tests via injectable git-runner and existing filesystem ops seams; add real local-git fixture tests without network.

**Non-Goals:**
- No manifest read/write (#3), no CLI commands or `fun init`/`fun update` rewiring (#7), no docs (#8).
- No transitive dependencies, submodules, authentication/token support, credential prompts, archive caching, concurrent install locking, or remote-probe smoke tests.
- No requirement changes to `dependency-specification` or `github-dependency-archive`; the only existing-capability delta is adding Windows read-only tree cleanup to `file-dependency-copy`, whose shared cleanup backend also affects GitHub/git cleanup behavior as noted in Context 11. No intentional behavior changes to those capabilities beyond that shared fix; no local duplicates of parser/archive/file/process functionality, and no local wide-character process implementation or fundamental issue filing (non-ASCII argument bytes are rejected).
- No command timeout (fundamental process spawn has none); git is expected to run non-interactively with quiet flags.
- No reuse of `ProcessSpawnOptions.environment` (`GIT_TERMINAL_PROMPT=0` unavailable) because the vendored process environment option is unimplemented; credential prompts for private URLs are a documented risk.
- No normalization or rewriting of raw `git+file://` paths; verbatim forms verified by spike 8 above are relied upon.

## Decisions

### 1. Module layout and public/internal API

Files:
- `src/package/git.h`: public constants, result enum, result struct, install entry, error message and dependency-named diagnostic formatting.
- `src/package/git.c`: validation, resolution, command orchestration, export read, filtered extraction, staged install, cleanup, error messages; shared code with no platform branches.
- `src/package/git_internal.h`: injectable `FunPackageGitOps`, limits struct, default ops/limits accessors, ops-aware install seam.
- `arch/package/windows-amd64/copy.c`: shared `fun_package_arch_remove_tree` updated to clear `FILE_ATTRIBUTE_READONLY` recursively before deletion (section 5.6); Linux backend unchanged.
- `tests/git-dependency/`: new suite mirroring `tests/github-dependency-archive/` (`test.c`, `platform.h`, `platform-windows-amd64.c`, `platform-linux-amd64.c`, `build-windows-amd64.bat`, `build-linux-amd64.sh`).

Public surface (names follow local `fun_`/package style; behavior is binding):

```c
#define FUN_PACKAGE_GIT_ARCHIVE_MAX_BYTES (256u * 1024u * 1024u)
#define FUN_PACKAGE_GIT_COMMIT_MAX_BYTES 40
#define FUN_PACKAGE_GIT_REF_MAX_BYTES 255

typedef enum {
    FUN_PACKAGE_GIT_OK = 0,
    FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT,
    FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
    FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT,
    FUN_PACKAGE_GIT_ERR_INVALID_NAME,
    FUN_PACKAGE_GIT_ERR_INVALID_PATH,
    FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
    FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
    FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL,
    FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND,
    FUN_PACKAGE_GIT_ERR_REFERENCE,
    FUN_PACKAGE_GIT_ERR_FETCH,
    FUN_PACKAGE_GIT_ERR_ARCHIVE,
    FUN_PACKAGE_GIT_ERR_ARCHIVE_TOO_LARGE,
    FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID,
    FUN_PACKAGE_GIT_ERR_IO,
    FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY,
    FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED
} FunPackageGitError;

typedef struct {
    char resolved_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1]; /* lowercase 40-hex, NUL-terminated; empty on failure */
} FunPackageGitResult;

FunPackageGitError fun_package_install_git(const FunDepSpec *spec,
                                           const char *name,
                                           FunPackageGitResult *result);
const char *fun_package_git_error_message(FunPackageGitError error);
FunPackageGitError fun_package_git_format_error(FunPackageGitError error,
                                                const char *name,
                                                char *output,
                                                size_t output_size);
```

`fun_package_install_git` uses default git ops, `fun_package_default_ops()`, and literal vendor root `vendor` (mirroring `fun_package_install_github`). `result` is mandatory; on any failure `resolved_commit[0] = '\0'`. `fun_package_git_error_message` returns static non-empty pairwise-distinct messages for every code including `OK`. `fun_package_git_format_error` has the exact same contract as the GitHub formatter: NULL name/output -> `NULL_ARGUMENT` (nothing written); zero-size or too-small buffer -> `BUFFER_TOO_SMALL` (nothing written, never truncated); otherwise writes NUL-terminated `"<message>: <name>"`, escaping bytes `< 0x20` and `0x7F` as `\xNN` uppercase and emitting bytes `>= 0x80` verbatim.

```c
typedef struct FunPackageGitOps {
    /* Run literal `git` with args[0] == "git" and args[1..] verbatim.
       Returns OK when the process completed (exit_code valid; may be non-zero),
       GIT_NOT_FOUND when the executable is absent, IO for spawn/await failure,
       or OUT_OF_MEMORY for allocation failure. Output pointers may be NULL and
       capacities may be 0 when a caller does not need that stream. */
    FunPackageGitError (*run)(const char *const *args,
                              char *stdout_data, size_t stdout_capacity,
                              size_t *stdout_length,
                              char *stderr_data, size_t stderr_capacity,
                              size_t *stderr_length,
                              int *exit_code);
} FunPackageGitOps;

typedef struct {
    size_t archive_max_bytes;
} FunPackageGitLimits;

const FunPackageGitOps *fun_package_git_default_ops(void);
FunPackageGitLimits fun_package_git_default_limits(void);
FunPackageGitError fun_package_install_git_at(
    const FunDepSpec *spec, const char *name, FunPackageGitResult *result,
    const char *vendor, size_t vendor_length,
    const FunPackageGitOps *git_ops, const FunPackageOps *fs_ops,
    const FunPackageGitLimits *limits); /* NULL limits = defaults */
```

`FunPackageGitOps.run` is process-level only and never returns phase errors: `OK` means the process completed (inspect `exit_code`), `GIT_NOT_FOUND` means git was absent, `IO` means spawn/await failure (including Windows command-line `ERROR_CODE_BUFFER_TOO_SMALL` and any other spawn failure), `OUT_OF_MEMORY` means allocation failure. Default ops use `fun_process_spawn("git", (const char **)args, NULL, &proc)` and `fun_async_await(&r, -1)`: `ERROR_CODE_PROCESS_NOT_FOUND` -> `GIT_NOT_FOUND`, `ERROR_CODE_MEMORY_ALLOCATION_FAILED` -> `OUT_OF_MEMORY`, any other spawn/await error (including `ERROR_CODE_BUFFER_TOO_SMALL`) -> `IO`, completion -> `OK` with `proc.exit_code`; captured stdout/stderr lengths are bounded by caller capacities, then `fun_process_free`. The installer translates these process-level results per command phase using the single-valued table in section 4 (for every phase, `GIT_NOT_FOUND` stays `GIT_NOT_FOUND`, `OUT_OF_MEMORY` stays `OUT_OF_MEMORY`, `IO` maps to that phase's category, and `OK` with non-zero exit also maps to that phase's category).

The ops seam lets tests inject a fake `run` that records `argv` exactly and returns scripted process results; tests can also copy `FunPackageOps` to inject filesystem faults exactly as the GitHub suite does.

### 2. Validation, scheme mapping, digest handling, precedence

**Precedence (pure and read-only, before any git command or filesystem mutation):**
1. NULL seam/pointer arguments (`git_ops`, `fs_ops`, `vendor` pointer; public/at `spec`, `name`, `result`) -> `NULL_ARGUMENT`.
2. Transport/scheme: `spec->transport != FUN_DEP_SPEC_TRANSPORT_GIT` or `spec->scheme` not one of `HTTPS`, `HTTP`, `SSH`, `GIT`, `GIT_FILE` -> `UNSUPPORTED_TRANSPORT`.
3. Malformed direct specification -> `INVALID_SPEC`:
   - `spec->source == NULL`;
   - source shorter than or not prefixed with the literal scheme prefix for `spec->scheme` (`https://` 8, `http://` 7, `ssh://` 6, `git://` 6, `git+file://` 11);
   - payload/locator after that prefix is empty (zero bytes) **for every scheme including `git+file://`**; parser already rejects empty source payloads, but direct structures reaching validation fail `INVALID_SPEC`;
   - URL schemes (`https/http/ssh/git`): payload contains embedded NUL -> `INVALID_SPEC`;
   - `has_ref` not 0 or 1; `has_ref == 1` with `ref == NULL`, `ref_length == 0`, `ref_length > 255`, or not `fun_dep_spec_reference_format_valid(ref, ref_length)`; a reference containing any byte `>= 0x80` fails `INVALID_SPEC` (ASCII argument constraint; shared parser otherwise accepts UTF-8 reference bytes);
   - `has_ref == 0` with `ref_length != 0` (regardless of whether `ref` is NULL or non-NULL), so `ref == NULL && ref_length > 0` is rejected; `has_ref == 0` with `ref_length == 0` is accepted whether `ref` is NULL or non-NULL;
   - `has_digest` not 0 or 1; when `has_digest == 1`, digest is not exactly 64 lowercase hexadecimal characters (uppercase direct-structure digest rejected; parser always normalizes); when `has_digest == 0`, digest buffer bytes are ignored (arbitrary non-zero bytes accepted, matching parser zeroing). Digest syntax/consistency is validated here even though valid digests are never verified or reported.
   - `latest` direct reference is not separately rejected here; the shared parser already rejects it for git schemes. Direct constructed structures with `ref == "latest"` are treated by normal tag/branch resolution (no lookup special case), preserving parser-owned restriction.
4. Dependency name validation via shared `fun_package_validate_name` -> `INVALID_NAME` (including `.fun-*` ASCII case-insensitive rejection; `.hidden` accepted).
5. Source locator / path validation (path validity and length are **one precedence stage** ordered explicitly: module ASCII/leading-dash checks return `INVALID_PATH` first; then the shared helper checks length `>= 4096` -> `PATH_TOO_LONG` before platform syntax -> `INVALID_PATH`; any path error outranks destination checks):
   - `git+file://`: non-empty raw path slice after literal `git+file://` (empty was `INVALID_SPEC` at step 3) is used verbatim, no percent-decoding/normalization. It SHALL be ASCII-only (all bytes `< 0x80`; non-ASCII -> `INVALID_PATH`) and SHALL NOT begin with `-` (`INVALID_PATH`, so git never parses a leading-dash raw path as an option). Shared `fun_package_validate_path` rules apply: valid UTF-8, no embedded NUL, total `< 4096` bytes, components `<= 255` UTF-8 bytes. Windows rejects control bytes `< 0x20`, characters `< > " | ? *`, colons except a drive-letter colon at index 1 after an ASCII alpha, and pre-prefixed extended/device prefixes (`\\?\`, `\\?\UNC\`, `\\.\`); Windows raw-path validation does **not** reject reserved device names (`CON`, `NUL`, etc.; only dependency-name validation does), and allows drive-rooted paths. Linux treats backslash and drive-like text as ordinary filename bytes -> `INVALID_PATH`/`PATH_TOO_LONG`.
   - URL schemes: locator is the full source slice (`https://...` etc), ASCII-only (any byte `>= 0x80` -> `INVALID_PATH`), copied verbatim into a fixed 4096-byte NUL-terminated buffer; content `>= 4096` bytes -> `PATH_TOO_LONG`; embedded NUL already rejected in step 3. No percent decoding or rewriting; spaces and shell-significant bytes preserved.
6. Install paths via `fun_package_validate_install_paths(fs_ops, vendor, vendor_length, name, ...)` -> `INVALID_PATH`/`PATH_TOO_LONG` before any directory creation or git command. Module vendor check runs first in this step: the vendor path itself SHALL be ASCII-only (non-ASCII byte `>= 0x80` -> `INVALID_PATH`, before shared length checks, because work paths derived from it are passed to git); dependency `name` may be non-ASCII because the staging leaf uses only the hex hash and the installed destination is not passed to git. **Before resolution**, also compose and validate the maximum **module-composed** temp child path `<vendor>/.fun-stage-<hash>-63/.fun-git/export.tar` (longest staging candidate path plus deepest path the module composes; shorter candidates, `.fun-git`, and `.fun-git/.git` are bounded by its component/length checks) through shared `fun_package_validate_path`, so module-composed temp overflow returns `PATH_TOO_LONG`/`INVALID_PATH` before any git command or directory mutation. Git-created internal paths (for example `<work>/.git/objects/xx/<38hex>`, longer than `/export.tar`) are not prevalidated; if a near-limit staging path makes git fail on such an internal path, the failure maps to the current phase error and cleanup removes staging/vendor. The actual composed work/export paths are revalidated defensively after staging; any failure there cleans staging/vendor.
7. Read-only destination checks via `fun_package_check_vendor_destination(fs_ops, vendor, vendor_length, destination, destination_length, ...)` -> `INVALID_DESTINATION` if vendor or destination exists as any non-directory entry (file, symlink, reparse point, other). This happens **before** resolution/git commands and creates/modifies nothing. The same check is repeated (minus pre-git ordering constraint) immediately before swap to catch races.

Digest handling: a valid parsed/direct digest is never verified, never reported, and there is no digest field in the result or digest error code. Direct malformed digest sentinel/syntax still fails `INVALID_SPEC` per step 3.

### 3. Resolution flow (no filesystem writes)

Resolution runs after pure/path validation and the read-only destination check, and before vendor/staging creation, so resolution or destination failure leaves `vendor/` untouched. Every git invocation is literal `git` with separate verbatim arguments, cwd left unchanged at the project working directory. Helper buffers: command args composed on stack from fixed 4096-byte path/locator buffers and 256-byte ref buffer; stdout/stderr each 4096-byte fixed buffers. Quiet flags keep output bounded; exact `ls-remote` selectors yield at most two lines.

Line-ending rule (strict, deterministic): every non-empty stdout line must end with exactly one LF (`\n`); a CR (`\r`) byte is rejected as malformed output, as are missing final LF, extra lines, or trailing bytes. Empty stdout (zero bytes) is valid only where "not found" is meaningful (missing ref/branch, missing peeled tag query). `rev-parse` output is exactly 40 lowercase hex chars followed by one LF; uppercase output from rev-parse is normalized then compared, but git normally emits lowercase.

Commit classification:
- **Commit pin**: `has_ref == 1`, `ref_length == 40`, all chars `[0-9A-Fa-f]` -> normalized lowercase 40-hex; no resolution command (no `ls-remote`); resolved commit is the normalized hash.
- **Tag/branch/absent** resolution:
  - Absent (`has_ref == 0`): run `git ls-remote --quiet -- <url> HEAD`; parse strictly one line `<40-hex>\tHEAD`; empty output -> `REFERENCE`; nonzero exit or malformed line -> `REFERENCE` (spawn/ops failures via section 4 mapping). Resolved commit = lowercase 40-hex. Selector for fetch = `HEAD`.
  - Explicit non-pin ref: run `git ls-remote --quiet -- <url> refs/tags/<ref>`.
    - If output is one valid line `<40-hex>\trefs/tags/<ref>` (exact name match), the ref is a tag. To peel annotated tags, run `git ls-remote --quiet -- <url> refs/tags/<ref>^{}` (single argument literally `refs/tags/<ref>^{}`): if it returns one valid line `<40-hex>\trefs/tags/<ref>^{}`, use that peeled commit; if it returns empty output, use the first query's hash (lightweight tag). Malformed second output/nonzero exit -> `REFERENCE`. Selector for fetch = `refs/tags/<ref>`.
    - If tag query output is empty (exit 0), run `git ls-remote --quiet -- <url> refs/heads/<ref>`: one valid line `<40-hex>\trefs/heads/<ref>` -> resolved commit; empty output -> `REFERENCE` (missing reference); malformed/nonzero exit -> `REFERENCE`. Selector for fetch = `refs/heads/<ref>`.
  - Two exact tag queries avoid prefix/glob ambiguity from a wildcard pattern while using the spike-verified peeled form. The shared reference validator plus module ASCII check guarantee ref bytes are valid ASCII reference characters; leading-dash raw paths are rejected before resolution, and `<url>` is either a scheme-prefixed URL (`https://` etc.) or cleared raw path, while all selector/pattern arguments are fixed `HEAD`/`refs/...` strings, so `--` option termination keeps them positional (spike 13). Non-hex 40-char refs are not commit pins; they follow tag-then-branch resolution.

### 4. Command model, fetch, verification, and export

**No `-C` anywhere.** All git commands run with the process cwd unchanged (the project working directory), and the temporary repository is addressed through `--git-dir=<work>/.git` where `<work>` is `<staging>/.fun-git` (relative when vendor is the default relative `"vendor"`, or absolute when the `_at` seam is given an absolute vendor). `init` takes `<work>` as its directory argument; subsequent commands use `--git-dir=<work>/.git` and never change cwd. This preserves relative raw paths (`../repo dir`) relative to the project cwd and makes `--output=<work>/export.tar` resolve from the project cwd (spike evidence 7-8).

Work directory: created with `fs_ops->create_directory(<work>)` (exclusive) after staging creation. Git repo state, `FETCH_HEAD`, and `export.tar` live inside `<work>`; the final installed tree is staging root after removing `<work>`.

**Single-valued ops/phase error mapping:** `FunPackageGitOps.run` returns process-level `OK`, `GIT_NOT_FOUND`, `IO`, or `OUT_OF_MEMORY`. For each phase below:
- `GIT_NOT_FOUND` -> `GIT_NOT_FOUND`;
- `OUT_OF_MEMORY` -> `OUT_OF_MEMORY`;
- `IO` (spawn/await failure) -> phase category (`REFERENCE`, `FETCH`, or `ARCHIVE` as listed);
- `OK` with `exit_code == 0` -> parse/continue;
- `OK` with `exit_code != 0` -> phase category.

| Phase | Command (argv items verbatim) | Success | Non-zero exit or ops `IO` |
|---|---|---|---|
| init | `git init --quiet -- <work>` | continue | `ARCHIVE` |
| fetch | `git --git-dir=<work>/.git fetch --quiet --depth 1 -- <url> <selector>` | continue | `FETCH` |
| rev-parse | `git --git-dir=<work>/.git rev-parse --verify --quiet FETCH_HEAD^{commit}` | 40-hex output must equal resolved commit else `FETCH`; malformed output -> `FETCH` | `FETCH` |
| archive | `git --git-dir=<work>/.git -c core.autocrlf=false archive --format=tar --output=<work>/export.tar FETCH_HEAD` | continue to archive read | `ARCHIVE` |

- **Option-injection safety:** every user-controlled positional argument (repository URL/raw path and init `<work>` directory) follows `--`; spike 13 verified `git ls-remote --quiet -- <url> HEAD`, `git --git-dir=... fetch --quiet --depth 1 -- <url> HEAD`, and `git init --quiet -- <work>` including a `-vendor/...` work dir. `rev-parse` and `archive` take only fixed `FETCH_HEAD^{commit}`/`FETCH_HEAD` positional arguments (no user input); `--git-dir=<work>/.git` and `--output=<work>/export.tar` are option=value arguments, so a leading-dash `_at` vendor path is safe there. Raw `git+file://` paths beginning `-` are rejected `INVALID_PATH` before git because git itself still blocks such local paths even after `--`.
- **ASCII argument constraint:** all values passed in argv (URL locator, raw path, reference, vendor-derived work/export paths) are validated ASCII-only (`< 0x80`) before git; non-ASCII is rejected (`INVALID_PATH` except non-ASCII reference `INVALID_SPEC`) rather than relying on Windows `CreateProcessA` ANSI transcoding.
- **Executable resolution:** Linux backend resolves literal `git` via `PATH`; Windows `CreateProcessA` checks the current/project directory before `PATH`, so a project-local `git.exe` could be launched (spec/design documented residual, no shell, no fundamental issue filed per instruction).
- `ls-remote` resolution phases map nonzero exit/malformed output/ops `IO` -> `REFERENCE` (except `GIT_NOT_FOUND`/`OUT_OF_MEMORY` as above).
- Fetch selector: `HEAD` (absent), `refs/tags/<ref>` (tag), `refs/heads/<ref>` (branch), or `<resolved-commit>` (commit pin). Fetch directly from `<url>`; no `origin` remote is created and no `git remote add` runs (spike 7-8 verified direct fetch with `--git-dir`).
- `rev-parse` verification catches a remote ref moving between resolution and fetch (or server mismatch): output not equal to resolved commit -> `FETCH`. No separate working-tree checkout is needed because archive exports the verified fetched commit.
- `-c core.autocrlf=false` overrides host/global and repo-local config so text files are not CRLF-converted by git on archive/checkout. Note: a repository's own `.gitattributes` entry explicitly setting `eol=crlf` (or other git-defined export eol conversion) can still change archived bytes by git's design; the deterministic-byte criterion and test fixtures use repositories without line-ending-converting attributes. The criterion is about host git configuration, and the exact test asserts `core.autocrlf=false` in archive argv plus installed LF bytes unchanged with repo-local/isolated `core.autocrlf=true`.
- All commands are quiet (`--quiet` on init/fetch/rev-parse; `ls-remote` uses exact selectors with `--quiet`; archive writes to file). `rev-parse`/`ls-remote` output is small; fixed 4096-byte capture buffers are bounded.
- Windows process spawn enforces a 4096-byte total command-line capacity (`WIN_PROCESS_COMMAND_LINE_CAPACITY`), lower than the 4095-byte locator cap plus command arguments. A spawn failure with `ERROR_CODE_BUFFER_TOO_SMALL` returns ops `IO` -> current phase error (`REFERENCE`/`FETCH`/`ARCHIVE`) without starting a child or truncating arguments; this residual behavior is stated in the spec's Locator length and command-line limits requirement.

### 5. Archive reading, bounds, extraction

After archive command succeeds:
1. Compose and validate `<work>/export.tar` (within `<work>`; failure cleanup as section 6). Open read-only, no-follow with fundamental file API: `ErrorResult open_result = fun_async_await_result(fun_file_open(&handle, path, FUN_FILE_READ | FUN_FILE_REQUIRE_EXISTING, FILE_MODE_AUTO), -1);` and likewise await `fun_file_size_of` with `fun_async_await_result(..., -1)`. Any open/size error including timeout (including missing/unreadable export) -> `IO`; size `> limits->archive_max_bytes` (default 256 MiB, matching GitHub decompressed cap) -> `ARCHIVE_TOO_LARGE` before allocation/extraction; size `0` -> `ARCHIVE_INVALID`.
2. Allocate exactly `size` bytes via fundamental memory; allocation failure -> `OUT_OF_MEMORY`. Read whole file via `fun_async_await_result(fun_file_read_whole(&handle, memory, &total), -1)`. Deterministic failure rule: any open/size/read/close error including timeout and `BUFFER_TOO_SMALL` (file grew past the size sized earlier) maps to `IO`; no second size reclassification and no over-cap overwrite (over-cap is solely initial `size > cap`). Close the handle and await `fun_async_await_result(fun_file_close(&handle), -1)`; close error -> `IO`. Missing/unreadable/directory export paths and over-cap/zero-size fixtures deterministically cover this mapping; read-growth/read/close/timeout mappings are defensive code paths without a file-op fault seam.
3. `fun_archive_tar_init(&reader, bytes, size)`; error -> `ARCHIVE_INVALID`. Call `fun_archive_extract` with `target_directory = staging`, `map_path = NULL` (repo-relative paths unchanged; no top-level folder strip), `filter` accepting paths beginning `arch/`, `include/`, or `src/`. Extractor errors -> `ARCHIVE_INVALID`; free tar buffer after extraction.
4. Extraction behavior comes from the vendored extractor as-is: non-regular/non-directory entries (symlinks etc.) are skipped; entries outside selected prefixes are filtered before unsafe-path validation and ignored; selected entries with traversal/unsafe paths fail `ARCHIVE_INVALID`; write failures fail `ARCHIVE_INVALID`. No local tar parser/filter codec is written.
5. Remove the temp work dir (`fs_ops->remove_tree(<work>)`) after extraction (removes `.git`, `FETCH_HEAD`, and exported tar). Failure -> `IO`; failure cleanup removes staging/vendor and no swap occurs. After removal staging contains only extracted `arch/`, `include/`, `src/` tree (possibly empty if repo has no selected dirs; still a valid install).
6. **Windows read-only cleanup:** `fun_package_arch_remove_tree` in `arch/package/windows-amd64/copy.c` is updated so that for non-reparse regular files and directories it clears `FILE_ATTRIBUTE_READONLY` with `SetFileAttributesW(ext, attrs & ~FILE_ATTRIBUTE_READONLY)` before `DeleteFileW`/`RemoveDirectoryW` (directories also when their expanded frame is popped, after children); missing entries remain ignored, attribute-clear/delete errors return `IO`, and existing reparse-point handling (remove link/junction itself, never follow) is unchanged. The Linux backend is unchanged: POSIX unlink removes read-only regular files in a writable directory, while a read-only directory cannot be removed and returns `IO`; the shared Linux cleanup test fixture therefore makes only regular files read-only (not directories), while Windows sets read-only on files and directories recursively. This shared Windows backend change is required because git creates read-only loose objects on Windows and is covered by a new `file-dependency-copy` requirement plus regression checks of copy/GitHub suites.

### 6. Staged install, cleanup, result, manifest

Flow in `fun_package_install_git_at(spec, name, result, vendor, vendor_length, git_ops, fs_ops, limits)`:
1. If `result != NULL`, initialize `result->resolved_commit[0] = '\0'` **before** validation (guarded so a NULL `result` is not dereferenced and returns `NULL_ARGUMENT` from validation). Run pure validation (section 2 steps 1-6, including maximum module-composed temp child path validation) and read-only destination checks (step 7) in the stated order. Any failure returns immediately; no git command runs before the destination check, and no filesystem mutation has occurred.
2. Resolve commit (section 3) with no filesystem writes (`ls-remote` only when needed; commit pins skip it). Resolution failure returns immediately with `vendor/` untouched.
3. Ensure vendor (`fun_package_ensure_vendor`, tracking `vendor_created`), create staging via `fun_package_create_staging` (`vendor/.fun-stage-<hash>-<n>`, 0..63, shared FNV-1a naming), and create `<staging>/.fun-git` (`fs_ops->create_directory`). Child paths were prevalidated as the maximum candidate before resolution; actual work/export paths are revalidated defensively; any failure cleans staging and newly created vendor and returns mapped error/`IO`/path error.
4. Run init/fetch/rev-parse/archive phases (section 4), archive read/cap/extraction (section 5 with awaited file operations), and remove `<work>` (Windows backend clears read-only loose-object attributes); on any error return after `remove_tree(staging)` and shared `fun_package_cleanup_vendor` (empty-vendor cleanup if created). Cleanup removal failure overrides error with `IO` except `ROLLBACK_FAILED` preserved; rollback-failure semantics match copy module.
5. Revalidate destination kind (`fun_package_entry_kind`): non-missing/non-directory or check error cleans staging/vendor and returns `INVALID_DESTINATION` or mapped copy error.
6. Call shared `fun_package_swap_staged(fs_ops, vendor, vendor_length, name, staging, staging_length)`; on error remove staging (if not already moved), preserve `ROLLBACK_FAILED` else cleanup failure -> `IO`, cleanup created vendor, return mapped error. On success, backup deletion is best-effort inside shared helper: failure still returns success and leaves the recognizable `.fun-backup-<h>-<n>` directory, matching file/GitHub semantics.
7. Copy resolved lowercase 40-hex commit into `result->resolved_commit` (NUL-terminated) and return `OK`.

Map copy errors exactly like GitHub: `NULL_ARGUMENT`, `INVALID_NAME`, `INVALID_PATH`, `PATH_TOO_LONG`, `DESTINATION_INVALID -> INVALID_DESTINATION`, `OUT_OF_MEMORY`, `ROLLBACK_FAILED`; everything else -> `IO`. The module never opens, reads, writes, or deletes `fun.ini`; outcome is independent of its presence.

### 7. Error mapping summary

| Failure/command | Result code |
|---|---|
| NULL args / bad seam arguments | `NULL_ARGUMENT` |
| non-git transport/scheme | `UNSUPPORTED_TRANSPORT` |
| malformed/inconsistent direct spec fields (source, empty payload, ref/has_ref, non-ASCII reference, digest syntax) | `INVALID_SPEC` |
| invalid dependency name (shared rules incl. `.fun-`) | `INVALID_NAME` |
| non-empty raw path invalid UTF-8/NUL/leading dash/non-ASCII/platform syntax or path validation failure (shared order: length first, then syntax) | `INVALID_PATH` |
| non-ASCII URL locator or vendor path | `INVALID_PATH` |
| URL locator >= 4096 bytes; path length/component/composed vendor/staging/backup/max module-composed temp child overflow | `PATH_TOO_LONG` |
| vendor/destination non-directory (regular file/symlink/reparse/`OTHER`) or recheck failure kind | `INVALID_DESTINATION` |
| diagnostic buffer null/zero/too-small | `NULL_ARGUMENT`/`BUFFER_TOO_SMALL` |
| git executable missing (`ERROR_CODE_PROCESS_NOT_FOUND`, ops `GIT_NOT_FOUND`) | `GIT_NOT_FOUND` (any phase) |
| ops `OUT_OF_MEMORY` (any phase) | `OUT_OF_MEMORY` |
| `ls-remote` nonzero exit, malformed output, empty missing ref, or ops `IO` (including Windows command-line spawn failure) | `REFERENCE` |
| `fetch` nonzero exit/malformed result or ops `IO`; `rev-parse` nonzero/mismatch/malformed or ops `IO` | `FETCH` |
| `init` or `archive` nonzero exit or ops `IO` (including Windows command-line spawn failure); git-created internal path overflow fails in the phase that hits it | `ARCHIVE` (or that phase's `REFERENCE`/`FETCH`) |
| exported archive > `archive_max_bytes` (initial size check) | `ARCHIVE_TOO_LARGE` |
| zero-byte export, tar init/extract failure, invalid tar, selected unsafe path | `ARCHIVE_INVALID` |
| missing/unreadable export awaited open/size/read/close failure or timeout, read-only attribute clear or delete failure, other filesystem operation/cleanup failure (unless rollback) | `IO` |
| allocation failure (including ops `OUT_OF_MEMORY`) | `OUT_OF_MEMORY` |
| swap rollback rename failure | `ROLLBACK_FAILED` |

Precedence of errors follows execution order in section 6: null -> transport -> invalid spec (including non-ASCII reference) -> invalid name -> path validation single stage ordered module ASCII/leading-dash checks (`INVALID_PATH`) first, then shared length `>= 4096` -> `PATH_TOO_LONG` before platform syntax -> `INVALID_PATH` (covering URL/raw/vendor and max module-composed temp child before any git command) -> destination check before resolution -> resolution -> staging/fetch/rev-parse/archive/read/extract/work removal -> swap/cleanup. Cleanup failure after an already-failed operation returns `IO` except failed rollback returns `ROLLBACK_FAILED` (matches file/GitHub specs).

### 8. Tests and build

New `tests/git-dependency/` mirrors existing suite pattern:
- Shared `test.c` with local string/check helpers (no stdlib), unit checks for error messages/distinctness, diagnostic formatting (NULL/zero/too-small/control byte escaping/UTF-8), validation precedence, digest ignored, scheme/raw-path mapping, resolution output parsing, commit normalization, error stage/result clearing, archive cap/invalid/filter cases, staged cleanup/rollback/manifest.
- `platform.h` + platform-specific helpers (Windows/Linux) for scratch directories, writing/reading fixture files, cwd switching, cleanup, obtaining temp paths, creating symlink/junction/reparse entries, read-only cleanup fixtures, deterministic exclusive-open-handle deletion-failure fixture on Windows, and reporting the platform-expected validation result for a shared raw-path case (same colon/backslash raw path `foo:bar\baz`: Windows expects `INVALID_PATH` with zero git invocations; Linux expects accepted/delivered verbatim). Shared `test.c` contains no platform branches and is built on both platforms; the Windows read-only cleanup helper sets `FILE_ATTRIBUTE_READONLY` recursively on files and directories, while the Linux helper makes only regular files read-only (leaving directories writable, matching the unchanged Linux backend where unlink of read-only files succeeds in writable parent directories but read-only directories fail `IO`), and both assert recursive removal succeeds. Windows deletion-failure test opens a file in the tree with a handle that denies delete sharing so `DeleteFileW` deterministically fails with access denied and `remove_tree` returns `IO` (attribute-clear failures share the same order/mapping; no Win32 fault hook is added).
- Fake `FunPackageGitOps.run` records argv strings exactly and returns scripted per-command outcomes; for archive commands it writes configurable tar fixture bytes to the `--output=<path>` argument (tests build tar fixtures in memory: headers + entries such as `arch/`, `include/`, `src/`, `docs/`, `README.md`, symlink entry, `../evil`, `src/../../evil`, malformed/truncated bytes), omits/removes the export file for I/O-fault tests, or returns failures/missing-git/memory/different ops process results. Fake `FunPackageOps` copies default table and overrides `create_directory`/`remove_tree`/`rename_path`/`entry_kind`/`list_directory` to inject cleanup/swap/rollback failures.
- Explicit injected-ops/fake-fs coverage:
  - **Git specification handling**: non-git transport (`github://`, `file://`) -> `UNSUPPORTED_TRANSPORT`; NULL spec/name/result/seam args -> `NULL_ARGUMENT`; malformed direct spec source (NULL, short, wrong prefix), empty payload incl. `git+file://` empty raw payload, ref inconsistencies both directions (`has_ref==1` with NULL/zero ref; `has_ref==0` with `ref_length>0` and NULL or non-NULL pointer), ref >255/bad format/non-ASCII reference `café` (invalid-spec under ASCII constraint), digest sentinel/invalid syntax and direct uppercase digest -> `INVALID_SPEC`; invalid names (empty/dot/separator/forbidden/control/.fun-* mixed case/invalid UTF-8/overlong) -> `INVALID_NAME`; `.hidden` valid.
  - **Digest fields ignored**: valid `#sha256=` mismatching repository content installs successfully; absent digest installs successfully and result records only commit (no digest field/error); direct `has_digest == 0` with arbitrary non-zero digest bytes accepted/ignored; `has_digest` other than 0/1 or `has_digest == 1` with malformed digest -> `INVALID_SPEC`.
  - **Schemes/raw paths/metacharacters**: all five schemes exact argv (URL vs raw path after `git+file://`) via fake ops and completed install; relative/absolute/drive/UNC raw paths with spaces passed exactly; raw `git+file://` path containing spaces plus cross-platform-valid metacharacters (`space`, `'`, `$`, `;`, `&`, e.g. `repo '$;& dir`) delivered exactly as one argv argument and injected install succeeds; explicit `git+file://..%20literal/repo` exact argv `..%20literal/repo` with no percent-decoding; leading-dash raw paths `-repo` and `--upload-pack=evil` -> `INVALID_PATH` with zero fake ops invocations; all user-controlled positional argv include `--` (`git ls-remote --quiet -- <url> ...`, `git ... fetch --quiet --depth 1 -- <url> <selector>`, `git init --quiet -- <work>`) and `_at` vendor path beginning `-vendor` is accepted with `--`-protected init/options; invalid raw path UTF-8/NUL/non-ASCII (`café`)/limits/Windows control-byte/forbidden-syntax/non-drive-colon/device-prefix -> `INVALID_PATH`/`PATH_TOO_LONG`; platform raw-path expected-result test for shared `foo:bar\baz` via platform helper; non-ASCII URL locator and non-ASCII `_at` vendor path -> `INVALID_PATH` with zero invocations; URLs with spaces/quotes/shell metacharacters (injected-ops install success, no real network claim) and temp/vendor path with spaces/quotes/cross-platform-valid metacharacters (`space`, `'`, `$`, `;`, `&`) via `_at` vendor seam verify every work/tar/`--git-dir`/`--output` argv item is single verbatim (work path contains spaced/metachar vendor path); allowed reference chars passed verbatim; arguments never shell-split; invalid/valid raw path double-backslash platform differences covered via expected-result hook.
  - **URL locator and command-line limits**: 4095-byte `https://` commit-pin locator accepted and delivered verbatim to fake ops (real Windows spawn may instead fail with documented phase error); 4096-byte locator -> `PATH_TOO_LONG` before fake ops is invoked; overlong platform command line is represented by process-level ops `IO` in each phase and mapped to `REFERENCE`/`FETCH`/`ARCHIVE` without truncation or partial install (Windows 4096-byte total command-line cap documented residual; no truncation).
  - **Validation order/destination**: deterministic combined-defect cases asserting precedence and zero git/filesystem mutation: non-git transport + invalid name -> `UNSUPPORTED_TRANSPORT`; invalid name + non-directory destination -> `INVALID_NAME`; oversized path + invalid platform syntax -> `PATH_TOO_LONG` (length before syntax); oversized raw path/URL/vendor path combined with module defects (non-ASCII or leading-dash raw path) -> `INVALID_PATH` (module checks before shared length); `vendor` itself non-directory and `vendor/<name>` regular file/symlink/reparse-point/`FUN_PACKAGE_ENTRY_OTHER` destination (fake `entry_kind` and/or platform helper) all reject with `INVALID_DESTINATION`, leave the entry untouched, create no staging, and fake ops records zero invocations (explicit `FUN_PACKAGE_ENTRY_OTHER` cases for both vendor and destination); maximum module-composed temp child path overflow (`<vendor>/.fun-stage-<hash>-63/.fun-git/export.tar` >=4096) rejects with `PATH_TOO_LONG` before fake ops/staging; git-internal path overflow simulation (fake ops phase failure after staging) maps to phase error with cleanup; NULL result returns `NULL_ARGUMENT` without dereference; paths too long reject before mutation.
  - **Resolution**: absent `HEAD`, commit pin both cases (no ls-remote), lightweight tag, annotated tag peeled via exact `refs/tags/<ref>^{}` query, branch-only, tag precedence over branch, missing ref with exit 0 empty output -> `REFERENCE`, non-hex 40-char treated as tag/branch, malformed output (CR, missing LF, extra lines, wrong refname) -> `REFERENCE`, resolution nonzero -> `REFERENCE`.
  - **Ops/phase mapping**: for each phase (`ls-remote`, `init`, `fetch`, `rev-parse`, `archive`), fake run returning `GIT_NOT_FOUND` -> `GIT_NOT_FOUND`, `IO` -> phase category, `OUT_OF_MEMORY` -> `OUT_OF_MEMORY`, exit non-zero -> phase category; rev-parse output mismatch/uppercase normalization; `archive` argv includes `-c core.autocrlf=false`.
  - **Archive/read**: missing export after archive exit 0 -> `IO` (awaited open error); export path replaced by a directory or unreadable entry -> `IO`; over injected small cap and default constant assertions -> `ARCHIVE_TOO_LARGE`; zero-byte/corrupt/malformed tar -> `ARCHIVE_INVALID`; fixture-covered awaited errors are missing/unreadable/directory open failures, over-cap initial size, and zero-size tar, while read-growth/read/close/timeout mappings are defensive code paths without a file-op fault seam; extraction filter only arch/include/src; symlink skipped; traversal outside ignored; selected traversal -> `ARCHIVE_INVALID`; no `.git`/tar/temp in installed tree; temp removed before swap; existing destination replaced; backup-deletion failure after successful swap still returns success with recognizable leftover backup; failure cleanup preserves existing destination/removes newly created vendor for init/staging/work-removal failures; successful controlled swap failure after old destination moved to backup restores backup, removes staging, and returns failure error; rollback failure leaves recognizable backup; cleanup failure overrides to `IO` except rollback; manifest failure unchanged and success in isolated directory without `fun.ini` does not create one (tests run only in isolated work dirs and never touch repository-root `fun.ini`).
  - **Read-only cleanup**: shared `remove_tree` test on a nested tree succeeds and leaves no entries — Windows helper sets `FILE_ATTRIBUTE_READONLY` recursively on files and directories, Linux helper makes only regular files read-only (directories remain writable; unchanged Linux backend cannot remove read-only directories), per the Windows-only `file-dependency-copy` delta; Windows deterministic deletion-failure test opens a file without delete sharing and asserts `remove_tree` returns `IO` (no Win32 fault hook; attribute-clear failure maps to the same `IO` branch); regression run of existing `tests/file-dependency-copy` and `tests/github-dependency-archive` suites on the current platform confirms the shared backend change preserves their behavior.
  - **Result/reporting/diagnostics**: resolved commit reported for absent/tag/branch/commit; failed at each stage clears result; messages/distinctness; format_error contract.
- Real local git fixtures (`git+file://` only, no network): test helper probes `git --version` via `fun_process_spawn`; if git is absent, real-git tests skip cleanly. When present, helper creates scratch repos with per-command `-c user.name/user.email` (no reliance on global config), commits files under `arch/`, `include/`, `src/`, `docs/`, root, plus LF text file, lightweight/annotated tags, branch, and hosts repos in paths containing spaces; sets repo-local `core.autocrlf=true` in one fixture (no line-ending-converting `.gitattributes`) and asserts installed LF bytes remain LF (complementing injected argv assertion). Tests install via `git+file://` raw paths: relative and absolute with spaces on both platforms; on Windows also drive-rooted `C:/...` path form and accessible loopback UNC form (`\\localhost\C$\...` or `//localhost/C$/...`, skipping UNC only if host share inaccessible). Assert absent ref (HEAD), tag, annotated tag, branch, lowercase/uppercase commit pin, filtered tree, no `.git`/temp files, and result commit equals fixture `rev-parse`. On Windows, real-git success and failure-after-staging cases verify the temp repository with read-only loose objects and staging are fully removed (exercising the shared read-only cleanup fix); all real git tests skip when git absent, and missing-git behavior is covered by injected ops.
- Build: add `src/package/git.c` to root `build-windows-amd64.bat` and `build-linux-amd64.sh` (bootstrap object names unchanged). New `tests/git-dependency/build-windows-amd64.bat` (CRLF batch) and `build-linux-amd64.sh` (LF executable) follow `tests/github-dependency-archive` scripts: link startup, test/platform files, `src/package/{copy,git,spec}.c`, platform package backend, and vendored fundamental modules needed by process/file/archive/extract/tar/memory/string/error/async support (including file handle/read/write arch and process arch sources already present in existing test scripts). QA owns full platform matrix (both suites/build scripts on Windows and Linux), smoke tests, and any network probe.

## Risks / Trade-offs

- **Private URL credential prompts** -> `ProcessSpawnOptions.environment` is unimplemented so `GIT_TERMINAL_PROMPT=0` cannot be set; auth/token support and interactive credential prompts are out of scope. Quiet flags and no shell keep inputs verbatim.
- **No subprocess timeout** -> git commands are expected non-interactive; no timeout knob exists in fundamental process API. Documented residual risk.
- **Windows stdout/stderr pipe limits** -> Windows process backend drains pipes after process exit; if a child fills the pipe buffer it can block. Mitigation: quiet flags (`--quiet` on init/fetch/rev-parse), `ls-remote` exact selectors (at most two lines), `rev-parse` one line, `archive --output=<file>` sends no stdout to pipe, fixed 4096-byte capture buffers.
- **Windows command-line capacity** -> spawn fails with `ERROR_CODE_BUFFER_TOO_SMALL` for very long command lines; Windows total capacity is 4096 bytes (`WIN_PROCESS_COMMAND_LINE_CAPACITY`), lower than the 4095-byte URL locator cap plus arguments. Spec states this residual behavior: URL locator >=4096 fails `PATH_TOO_LONG` before git; spawn failure maps via ops `IO` to the current phase error (`REFERENCE`/`FETCH`/`ARCHIVE`) cleanly, never truncating arguments. Tests cover locator 4095/4096 boundaries, per-phase injected IO mapping, ordinary/spaced/metacharacter paths.
- **Windows read-only git objects** -> git creates read-only loose objects; shared `fun_package_arch_remove_tree` previously failed on them. Mitigation: Windows backend clears `FILE_ATTRIBUTE_READONLY` recursively on regular files/directories before deletion (reparse handling and Linux behavior unchanged); failure still returns `IO`. New read-only cleanup tests (Windows files+directories; Linux read-only regular files only, since unchanged Linux backend fails read-only directories with `IO`) plus existing copy/GitHub suite regression and Windows real-git success/failure cleanup tests cover it.
- **Option injection through leading dashes** -> `git+file://-repo` or `--upload-pack=...` raw paths would be parsed as git options. Mitigation: reject leading-dash raw paths `INVALID_PATH` before git (also git blocks local strange pathnames) and pass `--` before every user-controlled positional (`ls-remote`, `fetch`, `init`); `_at` leading-dash vendor paths are safe via `--` and option=value `--git-dir=`/`--output=` paths. Verified by spike 13 and argv assertions.
- **Non-ASCII argument bytes** -> Windows `CreateProcessA` ANSI command line cannot guarantee byte-exact UTF-8; chosen rule rejects bytes `>= 0x80` in URL locator/raw path/vendor path (`INVALID_PATH`) and reference (`INVALID_SPEC`) before git on both platforms. No local wide-char process implementation and no fundamental issue filed (per instruction); non-ASCII dependency names remain allowed only because they are not passed to git arguments.
- **Windows executable search order** -> `CreateProcessA(NULL, ...)` searches the current/project directory before `PATH`, so a project-local `git.exe` could be launched instead of PATH git. Documented residual in spec/design (no shell involved; no fundamental issue filed per instruction).
- **Global git config** -> behavior could vary; mitigation: explicit refspecs/paths, `-c core.autocrlf=false`, tests set identity per command. `.gitattributes` explicit eol conversion can override archive line endings by git design and is outside the host-config criterion; tests use no eol-converting attributes. Other global settings (e.g., credential helpers) remain environment-dependent and out of scope.
- **Server restrictions on fetching arbitrary commits** -> commit pins are fetched by hash with shallow depth as verified in local spike; servers may reject unadvertised/unreachable fetch requests, surfaced as clear `FETCH` error. Not a crash or partial install.
- **Archive cap** -> 256 MiB default chosen to match GitHub decompressed cap; tests inject small limits through `FunPackageGitLimits` so cap behavior is deterministic without huge fixtures. Large real repositories over cap fail `ARCHIVE_TOO_LARGE` before extraction/allocation.
- **Git availability differences** -> git absent yields `GIT_NOT_FOUND`; real-git fixture tests skip when git is unavailable so CI without git still tests all module behavior via injected ops.
- **Raw path validity differs by platform** -> Windows rejects control bytes `<0x20`, `< > " | ? *`, non-drive colons, and `\\?\`/`\\.\` device prefixes, and allows drive-rooted paths; Windows raw-path validation does not reject reserved device names (only dependency-name validation does); Linux treats backslash/drive-like text as ordinary bytes. Shared path validator supplies both behaviors; tests use platform-expected-result hook and cross-platform-valid metacharacters for shared fixtures. Leading-dash and non-ASCII raw paths are rejected uniformly before git.
- **Near-limit staging and git-internal paths** -> prevalidation covers maximum module-composed temp child paths (`<work>`, `<work>/export.tar`); git-created internal paths such as `.git/objects/xx/<38hex>` are longer and may exceed path limits for near-4096 staging paths, failing with the current phase error and cleanup rather than pre-mutation `PATH_TOO_LONG`. Documented in spec/design as residual; tests cover module-composed overflow and phase-error cleanup simulation.

## Migration Plan

No public API changes. Add the new module and tests; wire `src/package/git.c` into checked-in bootstrap build scripts. The shared Windows `fun_package_arch_remove_tree` cleanup fix (clear read-only attributes recursively) is backward-compatible: successful removals still succeed and failures still return `IO`; existing copy/GitHub suites are regression-verified. No data migration or rollback steps needed; reverting the change removes the new module, build script entries, and the read-only cleanup fix.

## Open Questions

None; all behavioral decisions are resolved by the explore summary, spike evidence, and requirements above.
