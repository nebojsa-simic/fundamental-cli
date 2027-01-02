# Fundamental CLI - Claude Code Instructions

## Overview

CLI application built with the [Fundamental Library](https://github.com/nebojsa-simic/fundamental). Demonstrates the library's command-based architecture pattern. Binary: `fun.exe`.

## Build Commands

- **Windows**: `build-windows-amd64.bat` — bootstraps the matching released `fun` and runs `fun install` when `vendor\fundamental` is missing, then compiles
- **Linux**: `./build-linux-amd64.sh`
- **Tests**: `test-windows-amd64.bat` — bootstraps repo-root `fun.exe`/vendor when missing, then runs CLI tests
- **Code Formatting**: `code-format.bat`
- **Dependencies**: `fun install` installs manifest dependencies into `vendor/`; `fun update` updates GitHub dependencies

## Bootstrap and Dependencies

The repository does not track `vendor/` (ignored by `.gitignore`). Root `fun.ini` pins `fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=...`.

- `bootstrap-fun.sh` / `bootstrap-fun.ps1` read `version` from root `fun.ini`, download and SHA-256 verify the matching released `fun` (`curl`/`sha256sum` on Linux, PowerShell/.NET SHA-256 on Windows), save repo-root `fun`/`fun.exe`, and run `fun install` from the repository root. Network is required.
- `fun install` extracts only `arch/`, `include/`, and `src/` plus installer-written `VERSION`; it does not generate or install `.opencode/skills`.
- Local fundamental development: temporarily use `fundamental = git+file://../fundamental@<ref>` in a project manifest and run `fun install`; `<ref>` must resolve in the sibling `../fundamental` repository and be compatible with the CLI sources. No sibling copy scripts exist.

## Smoke Tests

End-to-end smoke tests that verify the full `fun init` → downloaded vendor → `fun build` → run cycle:

- **Windows**: `smoke-test-windows-amd64.bat` — builds the CLI with repo-root `fun.exe build` while backing up/restoring tracked `build-windows-amd64.bat`
- **Linux**: `./smoke-test-linux-amd64.sh` — builds the CLI with committed `./build-linux-amd64.sh`

**Run the smoke test after any change to:** `fun init` templates, `fun build` logic, executor, detector, generator, or platform detection. The smoke test creates `../fundamental-cli-smoke/`, runs the full workflow (including template sync and negative compile checks), and reports pass/fail counts. Set `FUN_SMOKE_LOCAL_FUNDAMENTAL=<ref>` for local-fundamental smoke mode using sibling `../fundamental` via `git+file://../fundamental@<ref>`.

## Architecture

```
src/
  main.c              Entry point (cli_main)
  cli/                CLI runtime: init, register, run
  commands/           One file pair per command (cmd_<name>.c/.h)
  build/              Build subsystem
  package/            fun.ini manifest and dependency management
  test/               Test discovery and runner
  tokenizer/          C source tokenizer
vendor/
  fundamental/        Installed fundamental dependency (gitignored)
tests/                 Test suites
openspec/              Change management
```

## Adding Commands

1. Create `src/commands/cmd_<name>.c` and `cmd_<name>.h`
2. Implement: `int cmd_<name>_execute(int argc, const char **argv)`
3. Register in `src/main.c`:
```c
cli_register((Command){
    .name = "<name>",
    .description = "Description",
    .execute = cmd_<name>_execute
});
```

## Current Commands

| Command | Description |
|---------|-------------|
| `version` | Show version information |
| `help` | Show help message |
| `init` | Initialize new fundamental project |
| `build` | Build project for current platform |
| `clean` | Remove build artifacts |

## Fundamental Library Skills

The fundamental library's AI agent skills live in the `nebojsa-simic/fundamental` repository under `.opencode/skills/` (or in a local fundamental checkout used during `git+file://` local development). `fun install` extracts only `arch/`, `include/`, and `src/` plus `VERSION` and does not generate or install library module skills into the vendor tree. Load the relevant library module skill from the fundamental repository (or local checkout) when writing code that uses the library. This repository keeps its own root `.opencode/skills/fundamental-expert/SKILL.md`.

## Rules

- Uses the installed fundamental library from `vendor/fundamental/` — includes via `vendor/fundamental/include/`
- All fundamental library rules apply: no C stdlib, `fun_` prefix, explicit error handling, caller-allocated memory
- See the `nebojsa-simic/fundamental` repository's `CLAUDE.md`, `AGENTS.md`, and `.opencode/skills/` (or a local fundamental checkout during local dev) for full library conventions
- Never duplicate fundamental library functionality in this repo; do not modify `vendor/fundamental/` by hand

## OpenSpec Workflow

Same workflow as fundamental library. See `openspec/` for specs and changes.
