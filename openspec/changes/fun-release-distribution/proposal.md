## Why

Installing `fun` today means cloning the repository and building it with GCC. There are no tags, no CI, no pre-built binaries and no install instructions, which blocks anyone who just wants to use the CLI. Publishing tested binaries automatically on every merge removes that barrier and makes releasing a non-event for maintainers.

## What Changes

- **New**: Automatic release on merge - every commit that lands on `main` through a squash-merged PR is built, smoke-tested and published as its own GitHub Release
- **New**: Branch-name driven versioning - `major/*` bumps major, `feature/*` bumps minor, any other branch prefix bumps patch; the release bot writes the new version back to `fun.ini` and tags `vX.Y.Z`
- **New**: `.github/workflows/release.yml` - builds `fun-windows-amd64.exe` and `fun-linux-amd64` on native runners, runs the smoke tests, publishes binaries with `.sha256` files and generated release notes
- **New**: Version injection - committed and generated build scripts read the `fun.ini` version and `vendor/fundamental/VERSION` at build time and pass both to the compiler as defines; `fun version` / `--version` report them instead of hardcoding `v0.1.0`
- **New**: README Installation section with copyable raw `curl` one-liners (download saved as `fun` / `fun.exe` in the current directory), optional checksum verification, Quick Start, and a copyable "For coding agents" block
- **New**: Maintainer release runbook (branch naming, how releases trigger, verification, rollback, skipping)
- **Modified**: Repository settings - `main` accepts changes only through squash-merged PRs (the release bot's version-bump commit is the single exception)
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

- **CI/CD**: New GitHub Actions workflow (triggered on push to `main` and on `pull_request`)
- **Build scripts**: `build-windows-amd64.bat` / `build-linux-amd64.sh`, and scripts emitted by `fun build`'s generator, read both the `fun.ini` version and `vendor/fundamental/VERSION` at build time and pass both defines
- **Repository settings**: squash-only merges, branch protection on `main` with a bypass for the release bot
- **Docs**: README install / quick-start / coding-agent sections; `docs/release.md` runbook
- **Versioning**: SemVer tags `vX.Y.Z` created by the release bot; `fun.ini` on `main` always matches the latest tag

## Tracking

- GitHub epic: https://github.com/nebojsa-simic/fundamental-cli/issues/17 (subtasks #18 - #25, milestone `v0.1.0`)
