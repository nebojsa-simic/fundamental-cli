## Why

Installing `fun` today means cloning the repository and building it with GCC. There are no tags, no CI, no pre-built binaries and no install instructions, which blocks anyone who just wants to use the CLI. Publishing tested binaries automatically on every merge removes that barrier and makes releasing a non-event for maintainers.

## What Changes

- **New**: Automatic release on merge - every commit that lands on `main` through a squash-merged PR is built, smoke-tested and published as its own GitHub Release
- **New**: Branch-name driven versioning - `major/*` bumps major, `feature/*` bumps minor, any other branch prefix bumps patch; the release bot writes the new version back to `fun.ini` and tags `vX.Y.Z`
- **New**: `.github/workflows/release.yml` - builds `fun-windows-amd64.exe` and `fun-linux-amd64` on native runners, runs the smoke tests, publishes binaries with `.sha256` files and generated release notes
- **New**: Version injection - committed and generated build scripts read the `fun.ini` version and `vendor/fundamental/VERSION` at build time and pass both to the compiler as defines; `fun version` / `--version` report them instead of hardcoding `v0.1.0`
- **New**: README Installation section with copyable raw `curl` one-liners (download saved as `fun` / `fun.exe` in the current directory), optional checksum verification, Quick Start, and a copyable "For coding agents" block
- **New**: Maintainer release runbook (`docs/release.md`, including the branch-naming section) and `.github/pull_request_template.md` with the branch-naming / release-impact rule
- **Modified**: Repository settings and policy - squash-only merges; an active repository ruleset on `main` requiring squash-merged PRs with required checks `plan`, `Build (windows-latest)` and `Build (ubuntu-latest)` from integration 15368, blocking deletion and non-fast-forward, with a repository-scoped deploy key (`release-finalize`, secret `RELEASE_DEPLOY_KEY`) as the sole bypass actor for the release workflow's fast-forward version-bump commit; the finalize checkout authenticates with `ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}`
- **Dropped**: the earlier `-O3 -DNDEBUG` release build idea - release binaries use the existing `-Os` + `strip` scripts unchanged

## Capabilities

### New Capabilities

- `automatic-release`: Merge-triggered, one-release-per-commit pipeline with branch-name driven version bumps
- `versioning`: Single version source in `fun.ini` plus the vendored fundamental version from `vendor/fundamental/VERSION`, both injected at build time and reported by the binary
- `release-building`: Windows amd64 and Linux amd64 release binaries built with the committed build scripts
- `binary-naming`: Platform-specific asset names (`fun-windows-amd64.exe`, `fun-linux-amd64`)
- `github-releases`: Tagged GitHub Releases with binaries, checksums and generated notes
- `release-notes`: Per-release notes generated from the merged PR, with a breaking-changes section for `major/*` branches
- `curl-installation`: One-line download commands per platform plus a coding-agent instruction block

### Modified Capabilities

- None. Scaffolded project READMEs are unchanged; agent skill scaffolding is covered by `fun-llm-skill`.

## Impact

- **CI/CD**: New GitHub Actions workflow (triggered on push to `main` and on `pull_request`), with the finalize checkout using `ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}` for git pushes
- **Build scripts**: `build-windows-amd64.bat` / `build-linux-amd64.sh`, and scripts emitted by `fun build`'s generator, read both the `fun.ini` version and `vendor/fundamental/VERSION` at build time and pass both defines
- **Repository settings and secrets**: squash-only merges; active repository ruleset on `main` (required checks `plan`, `Build (windows-latest)`, `Build (ubuntu-latest)` from integration 15368, deletion and non-fast-forward blocked, sole bypass actor `DeployKey` with `bypass_mode: always`); repository deploy key `release-finalize` (write) and secret `RELEASE_DEPLOY_KEY`
- **Docs**: README install / quick-start / coding-agent sections; `.github/pull_request_template.md`; `docs/release.md` runbook
- **Versioning**: SemVer tags `vX.Y.Z` created by the release bot; `fun.ini` on `main` always matches the latest tag

## Tracking

- GitHub epic: https://github.com/nebojsa-simic/fundamental-cli/issues/17 (subtasks #18 - #25, milestone `v0.1.0`)
