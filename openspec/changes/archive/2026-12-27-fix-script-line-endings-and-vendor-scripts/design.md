# Design

## Context

See `proposal.md` for motivation. The repository currently has no root `.gitattributes`, so a fresh clone on Windows with `core.autocrlf=true` checks out `vendor-fundamental.sh` with CRLF terminators. Bash treats the trailing `\r` as part of every path, so `cp -r ../fundamental/arch/. vendor/fundamental/arch/` copies into `vendor/fundamental/arch/\r` and leaves the real tree untouched while exiting 0. The Windows counterpart `vendor-fundamental.bat` referenced by `../fundamental/AGENTS.md` is missing, and `tests/tokenizer/build-linux-amd64.sh` is tracked as mode `100644` while the other tracked `.sh` files are `100755`. The sibling `../fundamental` repository already pins script line endings with `*.sh text eol=lf` and `*.bat text eol=crlf`.

## Goals / Non-Goals

**Goals:**
- Enforce LF checkouts for `*.sh` and CRLF checkouts for `*.bat` at the repository level and renormalize tracked scripts so Windows and Linux/WSL checkouts are consistent.
- Make `vendor-fundamental.sh` LF-only in effect, cwd-independent, fail-fast, source-validated, explicit-path, and verified after copying.
- Provide `vendor-fundamental.bat` with the same source-validation, copy, verification, and failure-reporting contract on Windows.
- Restore executable mode on every tracked `.sh` file.
- Verify the policy and both scripts end-to-end on Windows and Linux/WSL.

**Non-Goals:**
- Deleting stale destination files during vendoring; existing `cp`/`xcopy` behavior that leaves removed-upstream files in place is preserved and documented. The stale-file guarantee excludes path-type collisions: `xcopy` may replace a destination file occupying a source directory path with that directory, while `cp` fails on the same collision.
- Changing sibling `../fundamental/AGENTS.md`, `../fundamental` sources, or anything under `vendor/fundamental/` in this change.
- Changing C sources, `fun` binary behavior, `src/fun/vendor.c` release vendoring, or script contents beyond the hardening described here.
- Bulk-normalizing non-script file types (only `*.sh` and `*.bat` are pinned).

## Decisions

**Decision: Mirror fundamental's script rules in a new root `.gitattributes` and renormalize**

Create `.gitattributes` at the repository root with comments and exactly the script rules:
```
*.sh text eol=lf
*.bat text eol=crlf
```
`.sh` files are always stored and checked out with LF on every platform, fixing CRLF shell scripts under `core.autocrlf=true`. `.bat` files are stored normalized LF in the index and checked out with CRLF in the worktree, which cmd.exe expects. Only extension-scoped rules are added so unrelated binary/golden files are not touched. Alternatives: recommending `core.autocrlf=false` per developer (not enforceable by the repository, does not fix existing clones) or `* text=auto` (broader behavior change beyond the issue). After adding the file, run `git add --renormalize .` (which updates the index only) and inspect `git diff --cached` and `git ls-files --eol` to confirm tracked `.sh`/`.bat` index entries report the new attributes (`i/lf`) with no unintended content churn. Then refresh the current worktree from the index so existing `.sh` files become `w/lf` and existing `.bat` files become `w/crlf`: plain `git checkout -- '*.sh' '*.bat'` skips worktree files Git considers up-to-date (in particular existing `w/lf` `.bat` files), so delete the stale worktree copies of tracked script files first and restore them from the index with `git checkout -- '*.sh' '*.bat'`. Verify `git ls-files --eol` shows the expected `w/` values and `git status --porcelain -- '*.sh' '*.bat'` lists no script files. For the newly added `vendor-fundamental.bat`, stage it first (`git add vendor-fundamental.bat`), then delete the worktree copy and restore from the index (`rm`/`del` then `git checkout -- vendor-fundamental.bat`) because `git checkout --` fails on untracked paths and skips a stat-clean LF worktree file; verify `git ls-files --eol` reports `w/crlf`.

**Decision: Restore executable mode with Git index update**

Set `tests/tokenizer/build-linux-amd64.sh` to mode `100755` (for example `chmod +x` followed by `git update-index --chmod=+x` / `git add`) with no content change. Audit all tracked `*.sh` using `git ls-files -s -- '*.sh'` so every entry is `100755`; `.bat` files stay `100644`.

**Decision: `vendor-fundamental.sh` resolves its own directory and uses explicit, LF-safe destination paths**

Keep `#!/bin/bash`; add `set -e` at the top so any failed simple command (`cd`, `mktemp`, `mkdir`, `cp`, `cmp`) aborts the script and prevents a success message; `find` enumeration is guarded with an explicit failure check (see below) because process substitution cannot propagate its status. Do not rely on process substitution for enumeration: bash does not propagate the exit status of the command inside `< <(...)` to the parent shell, so a failing `find` there would yield zero loop iterations and a silent success. Resolve locations from the script itself:
```
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_ROOT="$SCRIPT_DIR/../fundamental"
DST_ROOT="$SCRIPT_DIR/vendor/fundamental"
```
This makes the script behave the same when invoked from the repository root, another directory, or Windows Git Bash, while still reading the sibling `../fundamental` tree. The four trees (`arch`, `src`, `include`, `.opencode/skills`) are fixed relative-path list entries iterated with quoted expansions. Because the script is LF-checked-out by the new attribute rule and destinations are built from fixed LF strings, no destination path can contain a carriage return; the old failure mode (`$'vendor/fundamental/arch/\r'`) becomes impossible. Alternatives: keep cwd-relative paths (fragile when invoked from elsewhere) or convert CRLF at runtime (masks the checkout problem and leaves other scripts broken).

**Decision: `vendor-fundamental.sh` validates all sources before copying anything**

Before any `mkdir` or `cp`, loop over the four relative paths and check `[ -d "$SRC_ROOT/$rel" ]`; on the first missing directory print an error naming the missing path to stderr and `exit 1`. This ensures a missing `../fundamental` checkout or module leaves `vendor/fundamental/` untouched and never falls through to partial success.

**Decision: `vendor-fundamental.sh` copies with `cp -r` and verifies tree contents with `find` + `cmp`**

For each tree, create the explicit destination directory (`mkdir -p "$DST_ROOT/$rel"`) and copy contents with `cp -r "$SRC_ROOT/$rel/." "$DST_ROOT/$rel/"`, preserving the existing copy-over semantics (extra destination files are not removed). After copying all four trees, verify content without relying on mtimes:
- Create a temporary directory with `TMP_DIR="$(mktemp -d)"` and register cleanup with `trap 'rm -rf "$TMP_DIR"' EXIT`.
- The temp files `$TMP_DIR/dirs` and `$TMP_DIR/files` are reused/overwritten per tree within the same loop iteration (never accumulated across trees): for each tree, overwrite them by redirecting `find` output with an explicit failure check, for example `find "$SRC_ROOT/$rel" -type d -print0 > "$TMP_DIR/dirs" || { echo "Error: failed to enumerate $rel" >&2; exit 1; }` (and similarly to `$TMP_DIR/files` for regular files). These are not process substitutions or command substitutions, so the nonzero `find` status is observed: the script prints an error naming the tree and exits non-zero; no loop runs on partial or missing enumeration and the success message cannot be reached.
- Immediately read back that tree's `$TMP_DIR/dirs` and `$TMP_DIR/files` with `while IFS= read -r -d '' entry; do ... done < "$TMP_DIR/dirs"` (and similarly for files) before the next tree overwrites them. Redirection from a regular file keeps the loop in the main shell so an explicit failure/exit terminates the script rather than a subshell.
- For each source directory, assert the matching destination directory exists; for each source regular file, assert the matching destination file exists and `cmp -s` reports identical bytes (and report the failing destination path to stderr on any mismatch).

On any mismatch, print the relative path and reason to stderr and exit non-zero before the success message. This catches missing or truncated copies even when `cp` returned success and passes when upstream is unchanged because it compares tree contents, not timestamps. Alternatives: process substitution `< <(find ...)` (rejected because its exit status is not propagated, allowing silent success on enumeration failure); `diff -r` also reports extra destination files as differences (conflicts with the stale-file non-goal unless "Only in" output is filtered, which is brittle); mtime/size checks can false-pass or false-fail after `cp` updates timestamps; `rsync --checksum` adds a dependency that may be absent at the cmd/WSL/bash environments. On success print an explicit message such as `Vendored fundamental into vendor/fundamental` and exit 0.

**Decision: `vendor-fundamental.bat` is a native cmd.exe script anchored at `%~dp0`, using `xcopy` and content verification**

Add a root `vendor-fundamental.bat` (CRLF-checked-out by the `.gitattributes` rule) starting with `@ECHO OFF` and `setlocal EnableExtensions DisableDelayedExpansion`. Anchor paths at `%~dp0` instead of assuming the caller's working directory:
```
set "SRC_ROOT=%~dp0..\fundamental"
set "DST_ROOT=%~dp0vendor\fundamental"
```
Iterate the same fixed relative list (`arch`, `src`, `include`, `.opencode\skills`):
- Preflight: `if not exist "%SRC_ROOT%\<rel>\"` print an error naming the missing directory to stderr and exit with a non-zero exit code before copying any tree.
- Copy: `xcopy "%SRC_ROOT%\<rel>" "%DST_ROOT%\<rel>\" /E /I /Y /H /Q` and check `if errorlevel 1` after each tree, jumping to a failure label that prints a copy error naming the tree to stderr and exits non-zero. `xcopy` is built into Windows and matches the documented non-deleting copy-over behavior for ordinary stale files; `/E` includes empty subdirectories and `/H` includes hidden files. (A path-type collision where a destination file sits at a source directory path is replaced by `xcopy` with that directory; this is excluded from the stale-file guarantee and a destination directory sitting where the source has a file makes `xcopy` fail.)
- Verify: after all four copies complete (never per-tree mid-copy), run one verification pass over all four trees. For each tree, enumerate source files with `dir /B /S /A-D` (an empty source tree is valid and yields zero files to check, so empty enumeration is not treated as a failure) and, using a helper subroutine, check each destination file exists and `fc /B` reports identical bytes; a missing destination file and a content mismatch each produce a distinct error message naming the failing path, and any missing file, `fc` difference, or `fc` command error jumps to the non-zero failure path.

Only after all four copies and the full verification pass succeed print a completion message and exit 0. Failure paths print script-specific error text to stderr so tests can distinguish the script's own failure handling from an unrelated nonzero exit. This gives Windows the same source checks, non-silent failures, and content verification as the shell script. Alternatives: `robocopy /E` (no `/MIR`) avoids deletions too, but its success exit codes 0-7 and comparison heuristics (size/time) require more interpretation; `copy` non-recursive; relying on Git Bash for Windows users violates the documented cmd.exe workflow. Verification uses `fc /B`/`if exist` rather than timestamps, with delayed expansion disabled so `!` in paths is not consumed. Unlike the shell script's `find`, batch source enumeration uses the cmd builtin `dir`, which cannot be PATH-shimmed and is not required as a separate fault-injected enumeration-failure branch; the tested failure branches are the copy step, missing destination files, and `fc` verification differences/errors.

**Decision: Verification strategy**

Use scratch workspaces with fake `../fundamental` trees and sentinel files so vendoring never mutates the developer's real sibling checkout:
- Fresh clone checks must work before the workflow's final commit: in a scratch directory, copy the working-tree files (tracked plus untracked non-ignored files such as `.gitattributes` and `vendor-fundamental.bat`, excluding `.git`, preserving file modes), run `git init`, `git add -A`, and `git commit` with a temporary identity to create a temporary verification repository containing the change; clone that temporary repository for the fresh-clone checks and delete the temporary repository/directory afterward (the implementation checkout's index and branch are untouched). Clone on Windows with `git clone -q -c core.autocrlf=true <temp-repo> <temp>\cli` and on Linux/WSL normally on the Linux filesystem; assert `.sh` files have no CR bytes (`vendor-fundamental.sh` LF), `.bat` files have CRLF, `git ls-files --eol` shows the expected attributes, `git status --porcelain` is empty, `git ls-files -s -- '*.sh'` entries are all `100755`, and `test -x` succeeds for tracked `.sh` files on Linux.
- Successful vendoring on both platforms from a fresh clone/scratch workspace: run the shell script (Linux/WSL and Git Bash) and the batch script (Windows cmd) against a fake complete `../fundamental`; assert sentinel files land at the real `vendor/fundamental/{arch,src,include,.opencode/skills}` paths with identical contents, no `\r`-suffixed directories exist, exit status is 0, and success text is printed; re-running with unchanged upstream also succeeds.
- Failure paths on both platforms: missing source directory (check each of the four) exits non-zero with an error naming it and leaves `vendor/fundamental/` unchanged with no success text. A blocked destination causes the real copy step itself to fail with a non-zero exit and no success text: on the shell script place a regular file at a destination subdirectory path (`vendor/fundamental/src/sub` where source `src` contains directory `sub`), so parent `mkdir -p` succeeds and `cp -r` fails; on Windows place a directory at a destination path where the source has a regular file (`vendor\fundamental\src\sub\sentinel.txt` as a directory), which real `xcopy` fails on with a non-zero exit ("Access denied", exit 4 in a probe). Do not block with a regular file at a source directory path for `xcopy`: it deletes that blocking file and succeeds, which is both a false failure test and a path-type-collision exception to the stale-file guarantee.
- Verification-branch fault tests on both platforms, using an executable no-op copy shim first in `PATH` that exits 0 without copying anything: (a) with the destination sentinel file absent, the script's own existence check must fail and report the missing path; (b) with the destination sentinel pre-created with different content, the script's own content comparison (`cmp`/`fc`) must fail and report the mismatch. Also fault-inject the comparison command (`cmp`/`fc`) to return 1 and verify non-zero exit without success text; on the shell script additionally fault-inject `find` to return 1 and verify the script reports an enumeration error, exits non-zero, and prints no success message. On POSIX/Git Bash, shims are executable scripts with a shebang and `chmod +x`; on Windows, shims (`xcopy.exe`, `fc.exe`) must be actual executable files (for example tiny C programs compiled with gcc) placed first in `PATH`, not `.bat`/`.cmd` files invoked without `call`, because a batch shim transfers control and never returns to `vendor-fundamental.bat`. Batch failure tests assert the script's own error text (for example verification failure naming the path) in addition to non-zero `%ERRORLEVEL%`, ruling out false passes from shim control transfer.
- Worktree refresh check: for the existing-script refresh (before staging new scripts or the mode change), delete stale worktree copies of tracked scripts and restore them with `git checkout -- '*.sh' '*.bat'`; verify `git ls-files --eol` reports `w/lf` for every tracked `.sh` and `w/crlf` for every tracked `.bat`, and `git status --porcelain -- '*.sh' '*.bat'` lists no script entries. After creating `vendor-fundamental.bat`, stage it (`git add`), delete its worktree copy, and restore it with `git checkout -- vendor-fundamental.bat`; verify `git ls-files --eol` reports `w/lf` for tracked `.sh` files and `w/crlf` for every tracked `.bat` including the new file, without asserting a clean status (the new file is intentionally staged as `A  vendor-fundamental.bat`, and the task 1.4 mode change on `tests/tokenizer/build-linux-amd64.sh` is expected to appear as a modified entry).
- Scope sanity: confirm `git diff` for existing build/smoke scripts other than `vendor-fundamental.sh` shows no content change (only attributes/mode as applicable), and run a smoke sanity build if needed.

## Risks / Trade-offs

- [Batch verification string handling can be brittle for exotic filenames containing `%` or other cmd metacharacters] -> Upstream fundamental source paths are plain ASCII; disable delayed expansion, use quoted `set "VAR=..."` and subroutines, and test on Windows with the real `../fundamental` layout.
- [Windows batch automation is harder to test from this environment] -> Run the batch script explicitly via `cmd /c` on Windows in a scratch workspace for success, missing-source, copy-failure, verification-failure, stale-file, and different-cwd cases; inspect exit codes with `%ERRORLEVEL%`.
- [Changing `.gitattributes` does not rewrite worktree files already checked out with the wrong EOL in existing clones until they are refreshed] -> Pulling the updated script blobs rewrites those files under the new rules; for untouched scripts delete the stale worktree copies and restore from the index with `git checkout -- '*.sh' '*.bat'` (or re-clone), since plain `git checkout --` skips stat-clean `w/lf` batch files, and confirm `git ls-files --eol`/fresh-clone results. No index content change is expected for existing tracked scripts beyond the updated vendor script.
- [Post-copy verification reads all files and could be slow for very large trees] -> Fundamental source trees are modest; per-file `cmp`/`fc` is acceptable and avoids false failures from mtimes.
- [Copy-over semantics leave stale files behind after upstream deletions] -> Explicit non-goal per `../fundamental/AGENTS.md`; scripts must not delete ordinary stale files (path-type collisions excluded), and stale-file preservation is tested.
- [Adding only `*.sh`/`*.bat` rules leaves other file types under `core.autocrlf` behavior] -> Intentional minimal scope for issue #11; no unrelated normalization churn.

## Migration Plan

Apply the `.gitattributes` policy, mode fix, script changes, and new batch script in one commit. Existing clones pull the new files; contributors who still have stale worktree script line endings should delete their stale worktree copies and restore them from the index with `git checkout -- '*.sh' '*.bat'` (or re-clone). Rollback is a normal revert of the commit; no data or generated artifacts require migration.
