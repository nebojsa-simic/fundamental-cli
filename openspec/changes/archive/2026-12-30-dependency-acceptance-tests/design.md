# Design

## Context

See `proposal.md` for motivation and `00-explore.md` decisions for the settled scope. This is a test-only change; existing behavior is already specified by the dependency and build specs under `openspec/specs/`. The CLI is freestanding C17 (`-nostdlib`, no C stdlib), tests use platform helper files with no OS headers in shared `test.c`, and build scripts list sources explicitly.

Existing coverage already handles most specification, manifest, individual installer, marker, and fake-installer command scenarios. The remaining acceptance gaps are:

- `tests/github-dependency-archive/test.c` computes expected archive digests with the same `fun_crypto_sha256` helper it exercises, so no published vector anchors the hash.
- `tests/dependency-commands/test.c` uses fake installer callbacks, so no offline test runs real `_at` installers through real manifest/marker orchestration and build generation.
- The offline CLI scripts (`tests/dependency-commands/cli-windows-amd64.bat` and `cli-linux-amd64.sh`) do not cover CRLF on Linux, line-numbered invalid dependency values, legacy bare `local`, spaces in file paths, or full vendor-tree preservation on failures.

Relevant seams and constraints (source-verified):

- `fun_dependency_{add,install,...}` accept a `FunDependencyOps.install` callback and read the manifest through the supplied `Config`; `fun_config_init_with_ops` accepts a scratch `get_exe_dir` and `cli_parse` wrapper.
- `fun_package_install_{github,git,file}_at` accept explicit vendor roots and ops; `FunPackageGithubOps.http_get` accepts a fake transport.
- `build_generate_current()` does **not** read the scratch manifest through that `Config`. It scans cwd (`src`, `vendor`) through `build_scan_sources_with_ops()`, but `build_config_load()` and `build_ini_read_name()` call production `fun_config_init(&cfg, "fun", 0, NULL)`, which resolves config from the test executable's directory or from mock environment injected through `fun_arch_set_envp`. Existing generator tests isolate this with a config-env helper (`FUN_NAME`, `FUN_CPU`) in `tests/github-dependency-archive`.
- On Windows, config env lookup checks the mock `fun_arch_set_envp` vector before the real environment, while `fun_process_spawn` uses `CreateProcessA` with the real process `PATH` (changeable with `SetEnvironmentVariableW`).
- On Linux, both config env lookup and `fun_process_spawn`'s `find_executable` read the single vector returned by `fun_arch_get_envp` (settable with `fun_arch_set_envp`). Config isolation and `PATH`-based git hiding must therefore coordinate through one environment snapshot/vector.

## Goals / Non-Goals

**Goals:**

- Close every issue #9 acceptance gap with deterministic, offline tests that use real installers, orchestration, markers, manifest bytes, and build generation where possible.
- Give Windows and Linux identical acceptance cases and prove byte-level preservation of manifest and complete vendor trees on digest mismatch and CLI failure paths.
- Keep tests independent of live network access and of changes to vendored fundamental.
- Keep implement-task verification scoped to the affected suite/script/build; the QA gate owns the full Windows + Linux matrix and smoke tests when production code changes.

**Non-Goals:**

- No new product behavior, command flags, dependency features, or documentation (#8).
- No live-network GitHub tests as required gates.
- No production seams added just for tests; only use existing public/internal `_at` APIs and existing ops injection.
- No spec deltas (`skip_specs: true`); existing capability specs remain the behavior contract.
- No modification of `vendor/fundamental/` (the Windows process-spawn quoting prerequisite is already vendored).

## Decisions

### 1. Test placement and SHA-256 vector

**Published SHA-256 vector**: add to `tests/github-dependency-archive/test.c`, which already owns archive digest reporting and links `sha256.c`. Add a group that calls `fun_crypto_sha256` on FIPS 180-4 published messages (empty, `"abc"`, and the 56-byte multi-block message), hex-encodes the resulting 32-byte digest with the existing lowercase hex helper pattern, and compares the lowercase hex encoding to the published values. `fun_crypto_sha256` writes raw bytes, not text; this wording avoids implying a hex API. Existing installer digest tests compute their expected digest through this function; anchoring the function to published vectors makes the whole chain non-circular. Alternative: precompute a fixed archive fixture digest by hand and embed it; rejected because it duplicates crypto data without testing the primitive vectors directly, and fixture archives may evolve.

**New `tests/dependency-acceptance/` suite**: create `test.c`, `platform.h`, `platform-windows-amd64.c`, `platform-linux-amd64.c`, `build-windows-amd64.bat`, and `build-linux-amd64.sh`, following the `tests/dependency-commands` layout and explicit-source build scripts. This suite links real package installers and orchestration (`dependency.c`, `manifest.c`, `marker.c`, `spec.c`, `github.c`, `git.c`, `copy.c`, build generator/config/detector/platform, and required fundamental sources). Alternative: extend `tests/dependency-commands/test.c`; rejected because that 150 KiB suite is built around fake installer rules and should stay focused on command orchestration unit seams, while acceptance needs a small harness with real `_at` installers.

**Extend existing CLI scripts**: add the new CLI cases to `tests/dependency-commands/cli-windows-amd64.bat` and `cli-linux-amd64.sh`. They already copy the built `fun` binary into a scratch project, define fixture/assert helpers, and own offline CLI behavior; creating separate scripts would duplicate fixture and comparison logic.

### 2. Acceptance harness uses real installers with injected transport

The acceptance suite's `FunDependencyOps.install` adapter dispatches by source kind to the real `_at` installers with the vendor root and `FunPackageOps` supplied by orchestration:

- GitHub: `fun_package_install_github_at` with a fake `FunPackageGithubOps.http_get` serving an in-memory fixed gzip/tar fixture (reusing the fixture builder pattern from `tests/github-dependency-archive`) and metadata/tag responses. Populate `outcome.pin.resolved_tag` and `archive_sha256` from `FunPackageGithubResult`.
- Git: `fun_package_install_git_at` with real `fun_package_git_default_ops()` against a local `git+file://` repository fixture created with real `git` commands (same pattern as `tests/git-dependency` real fixtures). Populate `resolved_commit`.
- File: `fun_package_install_file_at` with default copy ops against a real source tree.

A real `Config` initialized through `fun_config_init_with_ops` (scratch `get_exe_dir` + `cli_parse` wrapper around `fun_cli_parse_args`) points at the scratch project's `fun.ini` for all dependency orchestration (add/install/list/remove/marker writes). That Config does not control `build_generate_current()`; build-generation config isolation is handled separately in Decision 4. Tests drive `fun_dependency_add` and `fun_dependency_install` with real manifest/marker writes and capture stdout/stderr through the ops sinks.

Alternative rejected: reuse fake installer callbacks. Those never exercise digest verification, real extraction/staging, real git checkout, or file copy through manifest/marker orchestration.

### 3. Digest mismatch acceptance proves full-state preservation with two independent fixtures

Digest mismatch is exercised with two independent sub-fixtures so `fun_dependency_add` preflight never sees the target dependency already recorded:

- **Add fixture**: a fresh scratch project with a valid manifest that does **not** contain `ghlib`, plus a pre-existing orphan tree `vendor/ghlib/` with representative files and a `.fun-installed` marker. Snapshot `fun.ini` exact bytes and the complete `vendor/` tree. Run `fun_dependency_add` with `github://owner/ghlib@v1.0.0#sha256=<mismatch>` (repo `ghlib` so the derived default name is `ghlib`; fake transport serves the fixture archive whose real digest differs). Assert exit 1, stderr `Error: ghlib: GitHub dependency digest mismatch`, no `Added` stdout line, and manifest + vendor-tree snapshots byte-identical (the orphan tree and marker are preserved, no staging/backup entries).
- **Install fixture**: a separate fresh scratch project whose manifest contains `ghlib = github://owner/ghlib@v1.0.0#sha256=<mismatch>` (manifest key `ghlib` supplies the name) plus the same kind of pre-existing `vendor/ghlib/` tree and marker. Take its own before snapshot, run `fun_dependency_install`, and assert exit 1, stderr `Error: ghlib: GitHub dependency digest mismatch`, empty stdout, and its own manifest + vendor-tree snapshots byte-identical with no staging/backup entries.

Snapshots use a deterministic recursive platform helper recording every relative path, entry kind (directory vs regular file), and exact file bytes in sorted traversal order. Because the snapshot enumerates all entries, any `.fun-stage-*`/`.fun-backup-*` leftover or changed marker is detected. Alternative: assert only a few named files; rejected because issue #9 explicitly requires the manifest and vendor directory to be unchanged.

### 4. Build-generation proof and config isolation

After the mixed-source install succeeds, run real `build_generate_current()` with cwd set to the scratch project. Because this function resolves build config through production `fun_config_init(&cfg, "fun", 0, NULL)` (test executable dir or `FUN_*` mock env, not the scratch manifest), tests must isolate it explicitly:

- Use the platform environment helper (Decision 5) to set mock config env with deterministic `FUN_NAME` (for example `my-project`) and `FUN_CPU` (for example `avx512`) before each `build_generate_current()` call, and restore the previous environment in every path (success, failure, assertion abort).
- Do not assert that settings in the scratch `fun.ini` drive the generator; the generator scans the scratch cwd (`src/` and `vendor/`) while its settings come from the controlled env. This removes any leak from a stray `fun.ini` next to the test binary.
- Assert build generation succeeds, the platform-generated script exists, and it includes `-I vendor/<name>/include` for every installed dependency. Snapshot the scratch manifest and every marker before generation and assert they remain byte-identical afterward; this manifest/marker preservation check remains valid and independent of where build config came from.
- On Linux the config env vector preserves the original `PATH` entry when git must remain usable (mixed scenario) and coordinates with hiding in the no-git scenario per Decision 5.

Compiling the generated script in the C suite is out of scope (host compiler/CLI work); the CLI scripts already run `fun build` end-to-end on the built binary.

### 5. Environment helper for build config and git hiding

One platform environment helper owns all environment mutation for the acceptance suite, with a single save/restore snapshot per operation and restoration guaranteed in every path:

- **Windows**: config isolation uses a mock envp vector set with `fun_arch_set_envp`, containing `FUN_NAME=...` and `FUN_CPU=...` (config env lookup checks the mock vector first). Git hiding is separate at the OS level: save the process `PATH` with `GetEnvironmentVariableW`, create an empty scratch directory under `work/`, set `PATH` to it via `SetEnvironmentVariableW`, and restore the original value on end. `CreateProcessA` with `NULL` application and the real process `PATH` then cannot resolve git. The helper snapshots and restores both mechanisms.
- **Linux**: the new `platform-linux-amd64.c` `main()` must seed the environment with `fun_arch_set_envp((const char **)environ)` before calling `test_main()`, matching the existing test platforms, so the original vector (including `PATH`) exists and is non-NULL for save/restore and the real-git mixed scenario. Both config env lookup and `find_executable` read the vector from `fun_arch_get_envp()`, so the helper saves the original `envp` pointer, builds one static vector containing the original entries with `PATH=` replaced by the empty scratch directory when hiding git (or preserving the original `PATH=` when git stays usable) and with `FUN_NAME=...`/`FUN_CPU=...` inserted or replaced when build config is active, and installs it with `fun_arch_set_envp`. Non-`PATH` entries are preserved. The original pointer is restored on end. Config env and `PATH` are never mutated independently on Linux.
- **Self-check**: with git hiding active, the helper invokes `fun_process_spawn` directly for `git --version` and requires the raw process-spawn not-found failure (`ERROR_CODE_PROCESS_NOT_FOUND` in the `AsyncResult` error, not a git-module mapped code), proving git is unresolvable. When build config is active, the helper verifies via `fun_config_init(&cfg, "fun", 0, NULL)` that `name` and `cpu` read the requested deterministic values. It records whether git was resolvable before hiding; after restore it verifies the same resolution state (if initially available, `git --version` succeeds again). If hiding or restoration cannot be proven, the test fails explicitly (never skips and never leaves a TODO/spike).
- **No-git scenario**: with git hidden (and after the helper self-check), install a GitHub-only manifest through real `fun_dependency_install` + GitHub `_at` fake transport, then run `build_generate_current()` with deterministic build config env while git remains hidden, asserting success, installed tree/marker, and generated script include path. The helper restores the environment before final assertions/teardown so restoration is verified even if the scenario fails.
- **Mixed scenario**: git stays usable for the real local git fixture; `build_generate_current()` runs with deterministic config env whose Linux vector preserves the original `PATH`, then restores.

Alternative rejected: source-text audit alone (checks for process-spawn tokens); it is useful but weaker than exercising the real path with git unavailable. Alternative rejected: letting `build_generate_current()` rely on executable-dir config or scratch `fun.ini`; it does not read the scratch manifest and would leak host state.

### 6. CLI script extensions

Mirror each new case in both `cli-windows-amd64.bat` and `cli-linux-amd64.sh` using their existing `run_expect`/`assert_*` helpers and scratch project:

- **CRLF manifest**: create an explicit CRLF fixture on both platforms (batch uses CRLF; Linux writes `\r\n` bytes via `printf`), run `install`, `add`, `list`, and `remove`, and compare resulting manifest bytes to expected CRLF fixtures (manifest writer preserves dominant CRLF and existing bytes).
- **Line-numbered invalid dependency value**: use the fixture below (8 setting lines 1-8, blank line 9, `; dependencies` line 10, `good = file://shared` line 11, invalid value line 12), run `install` and `list` (and `add`/`remove` where useful), and assert exit 1, exact stderr line `fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme`, empty/unchanged success output, and unchanged manifest/vendor snapshots.
- **Legacy bare `local` rejection**: manifest fixture with `localdep = local` on line 11 (same settings/comment lines) asserts exit 1 and exact stderr `fun.ini:11: Manifest dependency value is not a valid dependency specification: key 'localdep': value 'local': Dependency specification is missing a URL scheme`; `fun add local` asserts exit 1 and exact stderr `Error: invalid dependency specification: Dependency specification is missing a URL scheme`; manifest/vendor unchanged in all cases.
- **Spaces in file paths**: source directory tree under a parent directory containing spaces with a valid leaf name (`dir with space/shared`). Pin the order: prepare the project manifest and `src/main.c`, run `fun add file://dir with space/shared`, assert copied tree/marker/manifest; remove `vendor`, run `fun install`, `fun list`, and `fun build` while `vendor/shared` exists, asserting the generated script includes `-I vendor/shared/include`; then run `fun remove shared` and assert `vendor/shared` is gone. Batch quoting must quote every path/argument; Linux uses quoted shell expansions.
- **Failure preservation**: snapshot manifest bytes and the recursive `vendor/` state before failing `add` (missing source/invalid spec), failing `install`, and failing `remove` (invalid manifest). For the failing `install` fixture, seed a valid dependency that is already installed with its matching tree and `.fun-installed` marker, plus a missing-source dependency, so the snapshot is taken after the valid installed state already exists and the failing run must leave it unchanged. After each failure assert manifest snapshot equal, vendor tree snapshot equal, and no `.fun-*` staging/backup entries remain. Snapshot mechanism on both platforms: the snapshot helper first records whether `vendor/` is absent; if absent, the after-compare requires it still absent, and if present it copies the tree to a snapshot directory, produces a sorted relative file-path listing, and compares each file byte-for-byte (Windows uses PowerShell; Linux uses `find`/`sort` plus `cmp -s`, which the Linux script already uses in `assert_equal`). No `diff` dependency.

Alternative rejected: put CRLF/space checks only in C unit suites; issue #9 asks for CLI acceptance coverage, and only the built binary proves CLI argument/path handling end to end.

### 7. Spec delta handling

Set `skip_specs: true` in `.openspec.yaml` because the change adds tests only and does not change externally specified behavior. The existing specs already define the expected outcomes these acceptance tests assert. If a test exposes a defect, the fix must conform to those existing specs and be the minimum needed; do not introduce new behavior or edit specs to match a bug. Task verification stays focused; QA is responsible for running both platform matrices and required smoke tests if production code changes.

## Risks / Trade-offs

- [Real git fixture requires git installed] → Mirror existing `tests/git-dependency` behavior: detect git availability via `git --version`; if unavailable, print explicit SKIP for the real-git portion while still running all other acceptance cases. QA environment is expected to have git and must confirm the real-git scenario actually ran on both platforms.
- [Environment mutation overlaps config and process spawn, especially on Linux] → Single platform helper owns one snapshot and one Linux envp vector, applies config env and PATH changes together, restores in every path, and self-checks both config values and git resolution before/after. Windows mock config env and process `PATH` are saved/restored together by the same helper.
- [Fake GitHub transaction/fixture builder duplicated from GitHub suite] → Keep fixture builder small and identical in behavior (fixed archive with `arch/`, `include/`, `src/` entries); accepted duplication avoids adding a shared test library/build target.
- [Windows batch quoting with spaces] → Quote all paths/variables in new cases and compare exact bytes; running Windows script locally during implement and both scripts in QA catches quoting mistakes.
- [Defect exposure may require production change] → Keep fix minimal and spec-conformant; if production changes occur, QA must run both existing smoke tests per AGENTS.md. No vendored edits.
- [Recursive snapshot buffer limits] → Fixture vendor trees are intentionally tiny; snapshot helper returns explicit failure if capacity is exceeded rather than truncating.

## Open Questions

None.
