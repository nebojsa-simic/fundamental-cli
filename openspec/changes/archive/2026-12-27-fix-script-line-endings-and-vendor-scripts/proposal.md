# Proposal

## Why

Windows checkouts corrupt the repository's shell and batch scripts because the repository has no root `.gitattributes` defining line-ending policy: with `core.autocrlf=true`, a fresh clone checks out `vendor-fundamental.sh` with CRLF line terminators, and bash then passes destinations ending in `\r` to `cp -r` (for example `vendor/fundamental/arch/\r`). Those copies land in stray `\r`-named directories while the real `vendor/fundamental/` tree stays untouched, and the script still exits 0. In addition, the Windows `vendor-fundamental.bat` that `../fundamental/AGENTS.md` tells contributors to run does not exist in this repository, and `tests/tokenizer/build-linux-amd64.sh` is tracked without the executable bit. See issue https://github.com/nebojsa-simic/fundamental-cli/issues/11.

## What Changes

- Add a root `.gitattributes` mirroring the sibling fundamental library's policy: `*.sh` is `text eol=lf` and `*.bat` is `text eol=crlf`. Renormalize tracked files so the repository's committed content and worktree checkout follow that policy.
- Harden `vendor-fundamental.sh` so it is safe to run as a Linux/Git Bash script: LF line endings, `set -e`, resolve paths from the script's own directory instead of relying on the caller's working directory, check that every required source directory under `../fundamental` exists, copy into explicit destination directories (never a path ending in `\r`), verify after copying that the destination trees match the source trees (content-based tree comparison, not mtimes), and fail with a non-zero exit status instead of silently succeeding when anything is missing or mismatched.
- Add `vendor-fundamental.bat` for Windows that performs the equivalent vendoring with source/existence checks and error propagation so failures return a non-zero exit status and never report success.
- Restore the executable bit on tracked shell scripts that lack it (`tests/tokenizer/build-linux-amd64.sh`) so `./script.sh` works from a fresh clone on Linux.
- Add OpenSpec specs/design/tasks and verify on Windows and Linux/WSL: fresh-clone EOLs for `.sh`/`.bat`, failure-path behavior for both vendor scripts, and successful vendoring into `vendor/fundamental/`.

Non-goals (explicitly out of scope):

- Deleting stale files during vendoring. The existing `cp`/`xcopy` copy-over behavior (which does not remove ordinary stale files deleted upstream; path-type collisions, where a destination file occupies a source directory path and `xcopy` replaces it with that directory, are excluded from the stale-file guarantee) remains as documented in `../fundamental/AGENTS.md` and the `vendor-scripts` spec/design.
- Editing sibling `../fundamental/AGENTS.md` or any source under `vendor/fundamental/`.
- Changing C code, `fun` binary behavior, `fun init`/`fun update` vendoring in `src/fun/vendor.c`, or existing build/smoke scripts' content beyond line-ending normalization and the mode fix.

## Capabilities

### New Capabilities

- `script-line-endings`: Repository-level checkout and mode policy for tracked shell and batch scripts (`.gitattributes` rules, renormalization, LF checkout for `*.sh`, CRLF checkout for `*.bat`, executable bit on tracked shell scripts).
- `vendor-scripts`: Behavior of the repository's developer vendoring scripts (`vendor-fundamental.sh` and `vendor-fundamental.bat`) when copying fundamental sources into `vendor/fundamental/`, including source existence checks, destination safety, post-copy verification, and non-zero failure reporting.

### Modified Capabilities

None.

## Impact

- `.gitattributes` (new root file)
- `vendor-fundamental.sh` (hardened)
- `vendor-fundamental.bat` (new)
- `tests/tokenizer/build-linux-amd64.sh` (file mode 100644 -> 100755; content unchanged)
- Tracked `*.sh` / `*.bat` files renormalized in the index according to the new attributes
- `vendor/fundamental/` contents only when the vendor scripts are run; no changes to C sources or the `fun` binary
- Out of scope: stale-file deletion during vendoring, sibling `../fundamental` repository files, and `src/fun/vendor.c` download/extraction logic
