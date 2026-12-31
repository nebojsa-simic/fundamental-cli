Tracked in GitHub epic #17 (https://github.com/nebojsa-simic/fundamental-cli/issues/17): groups 1-8 map to subtasks #18-#25.

## 1. Version injection (`versioning`)

- [x] 1.1 Both committed scripts (`build-windows-amd64.bat`, `build-linux-amd64.sh`) read `version` from `fun.ini` at build time (trimmed; `unknown` when `fun.ini` is missing or `version` is missing/empty) and `vendor/fundamental/VERSION` at build time (first line trimmed of surrounding whitespace and line endings; `unknown` when absent, empty, or whitespace-only), passing both to GCC as defines; verify in this repository (`name = fun`) that building with `version = 1.2.3` makes `build/fun-windows-amd64.exe version` / `build/fun-linux-amd64 version` print `fun v1.2.3`, and with `VERSION` first line `v0.3.0` / absent they print `Built with fundamental library v0.3.0` / `Built with fundamental library unknown`
- [x] 1.2 `fun build`'s generator emits scripts that read the same two version sources at build time (never baking values at generation time) using identical version parsing/fallback logic to the committed scripts while keeping unrelated existing script differences untouched; verify in this repository (`name = fun`) by regenerating, then changing `fun.ini` to `version = 1.2.3` and writing `vendor/fundamental/VERSION` with `v0.4.0`, building with the generated script, and confirming `build/fun-windows-amd64.exe version` / `build/fun-linux-amd64 version` print `fun v1.2.3` and `Built with fundamental library v0.4.0`
- [x] 1.3 CLI `src/commands/cmd_version.c` prints the injected versions instead of hardcoded `v0.1.0` (an `unknown` fallback for an undefined define is allowed; scaffold templates in `cmd_init.c` are out of scope) and `fun --version` prints the same output as `fun version`; verify both commands exit 0 and print `fun v1.2.3` for a `version = 1.2.3` build
- [x] 1.4 `fun version` reports the injected fundamental version from `vendor/fundamental/VERSION` (first line trimmed; `unknown` when the file is absent, empty, or whitespace-only); verify present first line `v0.3.0` with trailing newline prints `Built with fundamental library v0.3.0` and absent/empty/whitespace-only prints `Built with fundamental library unknown`
- [x] 1.5 Run both smoke tests (`smoke-test-windows-amd64.bat`, `smoke-test-linux-amd64.sh`) and verify both pass; also verify `fun version` and `fun --version` with injected defines and the `unknown` fallback on both platforms (full release matrix remains the release workflow's responsibility)

## 2. Release workflow (`automatic-release`)

- [ ] 2.1 Add `.github/workflows/release.yml` triggered on push to `main`
- [ ] 2.2 Resolve the PR head branch for each new commit since the last tag (`commits/{sha}/pulls` -> `head.ref`)
- [ ] 2.3 Implement the bump rule (`major/*` major, `feature/*` minor, else patch; base `0.0.0` when no tag exists)
- [ ] 2.4 Skip commits whose message contains `[skip release]` and commits that already have a tag
- [ ] 2.5 Serialize runs with a concurrency group; every run processes all commits since the last tag so queued or canceled runs lose nothing
- [ ] 2.6 Per release: create the version commit on top of the released commit (`fun.ini` bumped, message `Release vX.Y.Z [skip release]`), build from its tree, tag that commit `vX.Y.Z`
- [ ] 2.7 After publishing, push the version commit to `main` fast-forward-only when the released commit is the tip; on a rejected push skip and continue (the next run retries); never force-push or rebase
- [ ] 2.8 A commit whose build or smoke test fails gets no tag; the run continues with the next commits and finishes as failed listing the unreleased commits; a skipped commit is not released once a later commit has been released
- [ ] 2.9 Re-running a failed workflow completes the release without creating a duplicate version (a tag without a release is re-published)

## 3. Build and smoke-test matrix (`release-building`)

- [ ] 3.1 Build job on `windows-latest` and `ubuntu-latest` using the committed build scripts (verify GCC / MinGW-w64 and `strip` are available)
- [ ] 3.2 Run `smoke-test-windows-amd64.bat` / `smoke-test-linux-amd64.sh` against the built binary
- [ ] 3.3 Upload `fun-windows-amd64.exe` and `fun-linux-amd64` as workflow artifacts
- [ ] 3.4 Run the same build + smoke-test job on `pull_request` events

## 4. Publish (`github-releases`, `release-notes`, `binary-naming`)

- [ ] 4.1 Create the GitHub Release for tag `vX.Y.Z` as a draft, publish once all assets are attached
- [ ] 4.2 Upload both binaries and generate `fun-windows-amd64.exe.sha256` and `fun-linux-amd64.sha256`
- [ ] 4.3 Release notes: PR title, number and link of the released commit; "Breaking changes" section when the PR branch is `major/*`
- [ ] 4.4 Verify asset names are exactly `fun-windows-amd64.exe` and `fun-linux-amd64`

## 5. Repository settings and policy (`automatic-release`)

- [ ] 5.1 Disable merge commits and rebase merges (squash only) so one PR equals one commit
- [ ] 5.2 Protect `main`: require a PR and require the build + smoke-test check to pass
- [ ] 5.3 Add a ruleset bypass for `github-actions[bot]` (release bot's `fun.ini` bump commit only)
- [ ] 5.4 Document branch naming (`major/`, `feature/`, everything else) in the runbook and a PR template

## 6. README (`curl-installation`)

- [ ] 6.1 Installation section with copyable one-liners that save the binary as `fun.exe` / `fun` in the current directory (`curl.exe` on Windows)
- [ ] 6.2 Optional checksum verification step (`Get-FileHash` / `sha256sum`) and the pinned-version URL form
- [ ] 6.3 Quick Start: `.\fun.exe init`, `fun build`, `fun test` from the current directory
- [ ] 6.4 Copyable "For coding agents" block: install, verify, scaffold, build, test
- [ ] 6.5 Remove stale references (`./cli`, "Building" as the only way to get `fun`)

## 7. Release runbook

- [ ] 7.1 `docs/release.md`: how a release is triggered, branch naming, what the bot commits
- [ ] 7.2 Verification checklist after a release (assets, checksums, `fun version`, smoke on a clean machine)
- [ ] 7.3 Rollback: delete / yank the release and tag; numbering of the next release
- [ ] 7.4 How to skip a release (`[skip release]`) and how to recover a failed run

## 8. Validation

- [ ] 8.1 The first automated release (`v0.1.0`) is produced by merging the workflow PR
- [ ] 8.2 Install on a clean Windows machine with the README one-liner; `fun version` prints the release version
- [ ] 8.3 Install in a clean Linux container with the README one-liner; `fun version` prints the release version
- [ ] 8.4 Merge a `doc/*` PR and confirm a patch release with correct notes
