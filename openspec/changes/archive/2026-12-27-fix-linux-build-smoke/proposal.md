## Why

The Linux bootstrap build and the Linux smoke test fail: `build-linux-amd64.sh` has drifted from `build-windows-amd64.bat` and masks link errors by exiting 0, `fun build` generates a Linux script missing `-ffreestanding` and fail-fast behavior, and this repository's vendored fundamental tree has no `linux-amd64` implementation of `fun_platform_file_create`. As a result the CLI cannot be built or smoke-tested end-to-end on Linux from this repository.

The shared build-script generator this change touches also has pre-existing security/correctness defects: it interpolates the `fun.ini` project name and scanned source paths unquoted into generated shell/batch scripts (command injection via values such as `$(touch /tmp/pwned)x` or a filename `$(touch pwned2).c`), and its unbounded `build_append`/source-list serialization can advance past the script buffer or silently truncate (152 long-named sources produce a 267-byte truncated script). Both are in scope here because fixing the generated-script path must not preserve command execution or out-of-bounds/truncated generation. Additionally, `build_ini_read_name()` ignores `fun_string_copy()` failure so a `fun.ini` name of 64+ bytes leaves the `char name[64]` buffers uninitialized while reporting success (validation then reads/prints stack bytes), and validation errors echo rejected values verbatim, allowing raw ANSI/control bytes into terminal output.

## What Changes

- Bring the root `build-linux-amd64.sh` to source parity with `build-windows-amd64.bat` using `linux-amd64` architecture units and Linux startup, compile and link the AVX2/AVX512 math objects, add `-ffreestanding`, and stop on the first failing command so failures exit non-zero and do not print a false completion message. Also replace the stale `Uses -e main` header comment.
- Update the Linux build-script generator (`arch/build/linux-amd64/generator.c`) to emit `-ffreestanding` in the main compile/link command and enable `set -e` so generated scripts fail fast.
- Harden the shared build-script generator (`src/build/generator.c`) used by both the Linux and Windows generators so the `fun.ini` project name and every scanned source/object path cannot be interpreted as shell/batch command syntax: reject unsafe values with an explicit generation error before writing a script, while normal names and paths still generate working scripts.
- Make script and source-list construction bounded: capacity-check every append and source-list serialization; on overflow return an explicit generation error (`fun build` exits non-zero and no truncated script is written) instead of writing out of bounds or truncating.
- Handle over-long project names deterministically: check the `fun_string_copy` result in `build_ini_read_name`, zero-initialize the generator name buffers, and reject a `fun.ini` `name` of 64+ bytes with an explicit "Project name too long" generation error before validation/writing (never silently fall back to `app`, never read or print uninitialized stack bytes).
- Sanitize validation error values: escape or replace non-printable/control bytes (including ANSI/ESC, CR/LF) in rejected project names/paths shown in errors while still identifying the rejected field and keeping normal printable values readable.
- Correct the `build-linux-amd64.sh` header comment startup path to `vendor/fundamental/arch/startup/linux-amd64/linux.c`.
- Add the missing Linux raw-syscall `fun_platform_file_create` implementation at `vendor/fundamental/arch/filesystem/linux-amd64/file_create.c` so this repository's vendored tree links and runs freestanding Linux code that calls `fun_filesystem_create_file` (for example archive extraction) without libc; report `SYS_close` failure as a negative return.
- Format changed/added C files to pass `clang-format --dry-run --Werror`.
- The root Windows bootstrap `build-windows-amd64.bat` and Windows smoke behavior remain unchanged; the shared generator hardening applies to generated Linux and Windows scripts alike, leaving normal projects' behavior intact.

**Scope limitation:** Fresh Linux projects remain broken for two out-of-scope reasons. (1) Both `fun init` and `fun update` download the latest upstream fundamental release (currently v0.2.0), which lacks `arch/filesystem/linux-amd64/file_create.c`, so a project whose vendor tree comes from that release cannot link freestanding Linux builds until upstream ships the unit. (`fun update` extraction does not delete an existing local `file_create.c`, so a project that already carries this repo's patched unit keeps it when refreshing; a vendor refresh without the local patch fails only for the missing unit.) (2) The `fun init` scaffold template in `src/commands/cmd_init.c` (`T_SH`) writes a `build-linux-amd64.sh` that uses `-e main` even though the scaffold defines `cli_main` and the Linux startup unit defines `_start`, and lacks `-ffreestanding` and `set -e`; `fun init` projects fail even after upstream ships the unit, while `fun update` does not rewrite the scaffold script. Fixing upstream, the download path, or `cmd_init.c` templates is out of scope here; this change only repairs this repository's vendored tree and its Linux build/smoke workflow (the Linux smoke test copies this repo's patched vendor tree, not the downloaded release, and uses the `fun build` generator rather than the scaffolded script).

## Capabilities

### New Capabilities

- `linux-bootstrap-build`: Hand-maintained root Linux build script parity with the Windows bootstrap, freestanding compilation, and fail-fast error reporting.
- `linux-filesystem`: Linux platform file creation via raw system calls in this repository's vendored fundamental tree, without a C runtime.

### Modified Capabilities

- `build-generation`: Generated Linux build scripts compile/link as freestanding and stop on the first failure; generated Linux and Windows scripts safely handle project names/paths, reject over-long names deterministically, sanitize error values, and fail explicitly on oversized output.

## Impact

- `build-linux-amd64.sh`
- `arch/build/linux-amd64/generator.c`
- `src/build/generator.c` and `arch/build/windows-amd64/generator.c` (shared validation, bounded append/source-list handling, and Windows generator use of them)
- `vendor/fundamental/arch/filesystem/linux-amd64/file_create.c` (new, local to this repo's vendored tree; close-failure check and formatting)
- Embedded generator behavior in the `fun` binary; Linux smoke workflow exercised by `smoke-test-linux-amd64.sh`; generated Windows script path also hardened for normal/unsafe/oversized inputs
- Out of scope: upstream fundamental release changes, the `cmd_init.c` scaffold template, the root `build-windows-amd64.bat` script, executor output semantics, smoke-test scripts, and fresh `fun init`/`fun update` projects that download the upstream vendor tree
