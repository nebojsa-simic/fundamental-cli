# AGENTS.md - Fundamental CLI Development Guide

## Build Commands

- **Windows**: `build-windows-amd64.bat` — bootstraps the released `fun` matching root `fun.ini` version when `vendor\fundamental` is missing, runs `fun install`, then compiles `fun.exe`
- **Linux**: `./build-linux-amd64.sh` — same bootstrap/install flow using `curl`/`sha256sum`, then compiles `fun`
- **Code Formatting**: `code-format.bat` (Windows) / `./code-format.sh` (Linux)
- **Dependencies**: `fun install` installs manifest dependencies into `vendor/`; `fun update` advances GitHub dependencies

## Bootstrap and Vendoring

This repository is vendorless: `/vendor/` is gitignored and root `fun.ini` is a flat manifest with a pinned `fundamental` dependency (`github://nebojsa-simic/fundamental@v0.3.1#sha256=...`).

- `fun init` scaffolds a project and installs the `fundamental` dependency into `vendor/fundamental/` from the manifest.
- `fun update` updates GitHub dependencies in `vendor/` from a project root.
- `fun install` extracts only `arch/`, `include/`, and `src/` from the dependency archive and writes `vendor/<name>/VERSION`; dependency commands write the `.fun-installed` marker. It does NOT generate or install `.opencode/skills`.
- `bootstrap-fun.sh` and `bootstrap-fun.ps1` read `version` from root `fun.ini`, download the matching released `fun` and `.sha256` asset from `nebojsa-simic/fundamental-cli` releases, verify SHA-256 (`curl`/`sha256sum` on Linux, PowerShell/.NET SHA-256 on Windows), save repo-root `fun`/`fun.exe` only after verification, and run `fun install` from the repository root. Network is required; no version or digest is hardcoded in the scripts.
- Build scripts invoke bootstrap automatically when `vendor/fundamental` is missing; `test-windows-amd64.bat` also bootstraps when repo-root `fun.exe` is missing.

The CLI builds with `-nostdlib`; the build links `-lgcc` for stack-probing (`__chkstk_ms`), which is required because TLS handshake code has stack frames larger than one page.

## Local Fundamental Development

Local fundamental changes are consumed through a `git+file://` dependency:

- Temporarily set `fundamental = git+file://../fundamental@<ref>` in a project's `fun.ini` (for example the root manifest) and run `fun install`. `vendor/fundamental/VERSION` records the resolved lowercase commit; the manifest line is unchanged.
- `<ref>` must resolve in the sibling `../fundamental` repository and be compatible with the CLI sources (use a compatible tag such as `v0.3.1` when in doubt).
- Sibling-copy vendor scripts are absent; use `git+file://` and `fun install` instead.

## Smoke Tests

End-to-end tests that verify the full `fun init` → downloaded vendor → `fun build` → run cycle:

- **Windows**: `smoke-test-windows-amd64.bat`
- **Linux**: `./smoke-test-linux-amd64.sh`

**Run the smoke test after any change to:** `fun init` templates, `fun build` logic, executor, detector, generator, or platform detection. The smoke test creates `../fundamental-cli-smoke/` and verifies the real `fun init` download, scaffold scripts, template synchronization, `VERSION`, and app execution.

Set `FUN_SMOKE_LOCAL_FUNDAMENTAL=<ref>` to run the local-fundamental smoke mode using a sibling `../fundamental` checkout via `git+file://../fundamental@<ref>` and `fun install`. Windows smoke builds the CLI with repo-root `fun.exe build` (backing up and restoring tracked `build-windows-amd64.bat`); Linux smoke builds the CLI with the committed `./build-linux-amd64.sh`. Wiring a job in the fundamental repository's workflow to invoke this local mode is a documented follow-up outside this repository.

## Architecture

```
src/
  main.c              Entry point (cli_main)
  cli/                CLI runtime: init, register, run
  commands/           One file pair per command (cmd_<name>.c/.h)
  build/              Build subsystem (detector, generator, executor, config)
  package/            fun.ini manifest and dependency management
  test/               Test discovery and runner
  tokenizer/          C source tokenizer
vendor/
  fundamental/        Installed fundamental dependency (gitignored; fun install)
```

## Adding Commands

1. Create `src/commands/cmd_<name>.c` and `cmd_<name>.h`
2. Implement: `int cmd_<name>_execute(int argc, const char **argv)`
3. Register in `src/main.c` with `cli_register(...)`
4. Add both source files to `build-windows-amd64.bat` and `build-linux-amd64.sh`

## Fundamental Library Skills

The fundamental library's AI agent skills live in the `nebojsa-simic/fundamental` repository under `.opencode/skills/` (or in a local fundamental checkout used during `git+file://` local development). `fun install` extracts only `arch/`, `include/`, and `src/` plus `VERSION` and does not generate or install library module skills into the vendor tree. Load the relevant library module skill from the fundamental repository (or local checkout) before writing code that uses the library. This repository keeps its own root `.opencode/skills/fundamental-expert/SKILL.md`.

## Rules

- Uses the installed fundamental library under `vendor/fundamental/` — includes via `vendor/fundamental/include/`; populate it with the build scripts/bootstrap or `fun install`
- All fundamental library rules apply: no C stdlib, `fun_` prefix, explicit error handling, caller-allocated memory
- See the `nebojsa-simic/fundamental` repository's `CLAUDE.md`, `AGENTS.md`, and `.opencode/skills/` (or a local fundamental checkout during local dev) for full library conventions
- **Never duplicate or replace fundamental library functionality in this repo.** Do not write local parsers, validators, codecs, HTTP/TLS/process/JSON/INI/config/archive/crypto helpers, or other workarounds for missing or buggy fundamental modules. If a fundamental module is missing, incomplete, or broken, file a GitHub issue in `nebojsa-simic/fundamental`, wait until it is fixed and released, then run `fun update` and consume the library API. Do not modify `vendor/fundamental/` by hand.

## OpenSpec Workflow

Same workflow as fundamental library. See `openspec/` for specs and changes.
