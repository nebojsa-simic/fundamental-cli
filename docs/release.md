# Release runbook

## Branch naming and version bumps

Release versions are derived from the head branch name of the pull request that produced the commit on `main`. Every pull request is squash-merged into exactly one commit and triggers one automatic release, so the branch name determines the version bump:

- `major/*` branches bump **major** (breaking changes; the release notes include a `## Breaking changes` section).
- `feature/*` branches bump **minor**.
- Any other branch name (`fix/*`, `chore/*`, `doc/*`, or an unrecognized prefix) bumps **patch**.

## How a release is triggered

The `Release` workflow (`.github/workflows/release.yml`) runs on every push to `main` and on every pull request targeting `main`. Repository settings allow squash merges only, and the active `main` ruleset requires a pull request with the required checks `plan`, `Build (windows-latest)` and `Build (ubuntu-latest)` and blocks deletion and non-fast-forward updates. Its only bypass actor is a `DeployKey` with `actor_id: null` and `bypass_mode: always`, which applies to **every** deploy key on the repository; keep `release-finalize` (used by the finalize checkout) as the repository's only deploy key.

- **Pull request run:** builds the pull request merge commit on Windows and Linux (`Build (windows-latest)` / `Build (ubuntu-latest)`) and runs the platform smoke tests. It creates no tag, version commit or GitHub Release.
- **Push to `main` run:** runs three jobs:
  - `plan` lists unreleased mainline (first-parent) commits oldest to newest since the highest SemVer `vX.Y.Z` tag (including a dangling tag; malformed `v*` tags are ignored) and plans one release per commit. With no tag the base version is `0.0.0` and only commits introduced by that push are candidates. The bump for each commit follows the [branch naming rule](#branch-naming-and-version-bumps); versions are assigned in one sequence across all planned commits, oldest to newest.
  - `build` runs one Windows and one Linux leg per planned release. Each leg checks out the released commit, rewrites the `version` line in `fun.ini` to `version = X.Y.Z` using `.github/scripts/set-fun-ini-version.sh` (only that line changes), builds with the committed `build-windows-amd64.bat` / `build-linux-amd64.sh` and runs the platform smoke test. A failed build or smoke test uploads no artifact, so that commit is not released.
  - `finalize` verifies both platform artifacts exist in the workflow run, creates the version commit and tag, publishes the GitHub Release and updates `main` (see below). It is the only job with write permission and checks out with the `RELEASE_DEPLOY_KEY` deploy key so its tag and fast-forward `main` pushes authenticate over SSH.

Commits whose subject line contains the literal substring `[skip release]` or that have a commit-message line whose whitespace-trimmed content is exactly `[skip release]` (a standalone marker line), and commits already covered by an existing `vX.Y.Z` tag, are skipped and consume no version. A mention of `[skip release]` only in body prose (for example in backticks while documenting how to skip) does not skip a commit. Workflow runs are serialized in the `release-${{ github.ref }}` concurrency group with `cancel-in-progress: false`: an in-progress release is never canceled, a pending run may be superseded, and the next run plans every commit left since the highest SemVer tag. On a pull request, `plan` emits only two build entries for the pull request merge commit and no releases (`count` is 0).

## What the release bot commits and publishes

For each planned release `vX.Y.Z`, `finalize`:

1. Requires both platform artifacts for that release from the same workflow run (`vX.Y.Z-fun-windows-amd64.exe` and `vX.Y.Z-fun-linux-amd64`). If either is missing, the commit is not tagged, gets no version commit and no `main` push, later planned commits continue, and the run ends non-zero listing the commit under `Unreleased commits`.
2. Creates a **version commit** on top of the released commit with git plumbing, changing only `fun.ini`:
   - message: `Release vX.Y.Z [skip release]`
   - author and committer: `github-actions[bot] <41898282+github-actions[bot]@users.noreply.github.com>`
   - diff: only the `version` line of `fun.ini`, rewritten to `version = X.Y.Z` (every other byte is preserved)
3. Tags that version commit with a lightweight tag `vX.Y.Z` (the tag target's parent is the released commit) and pushes the tag non-force. It never moves, deletes or replaces an existing tag: if `vX.Y.Z` already exists pointing at something other than the expected version commit, finalize fails closed, leaves the tag untouched, records the commit as unreleased and exits non-zero.
4. Publishes the GitHub Release for `vX.Y.Z` as a draft, uploads the four assets, verifies from a fresh releases listing that the asset set is exactly the four expected names, and only then publishes the draft. Release notes are generated from the merged pull request: `## <title>` and `Merged pull request #N: <url>`; a `major/*` branch also gets a `## Breaking changes` section. A commit without a pull request uses the commit subject and its 7-character SHA link. Notes are never taken from the bot's `Release vX.Y.Z [skip release]` commit. Do not edit notes by hand.
5. Only after publication succeeds, pushes the version commit to `main` with a non-force, fast-forward-only push, and only when the released commit is still the remote `main` tip. If `main` moved, or the push is rejected, that push is skipped without failing the run; the tag and version commit remain reachable through the tag. In a multi-release run only the newest release's version commit reaches `main`; earlier releases in that run stay reachable through their tags only. The bot never force-pushes and never rebases.

The four release assets are always:

- `fun-windows-amd64.exe`
- `fun-windows-amd64.exe.sha256`
- `fun-linux-amd64`
- `fun-linux-amd64.sha256`

Each `.sha256` file is one line, `<lowercase-hex-sha256>  <asset>` (two spaces, trailing newline), compatible with `sha256sum -c`. Binaries are built from the tagged tree (same `fun.ini` version), so `fun version` reports `fun vX.Y.Z` and `fun --version` prints the same output. `main`'s `fun.ini` matches the newest tag once its version commit is pushed.

Because the version commit is pushed with the deploy key, that push triggers one additional `Release` run on `main`. It plans zero releases because the subject line of the version commit (`Release vX.Y.Z [skip release]`) contains `[skip release]`, so `plan` succeeds and `build` and `finalize` are skipped. This is expected.

## Verify a release

Run these checks from a clone of the repository with `gh` authenticated. Replace `vX.Y.Z` with the release tag.

1. **Workflow run succeeded.** Find the run IDs with `gh run list --workflow release.yml --branch main --limit 5`, then inspect the jobs of the relevant run:

   ```bash
   gh run view <run-id>
   gh run view <run-id> --json jobs --jq '.jobs[] | "\(.name): \(.conclusion // .status)"'
   ```

   For the push run, expect `plan`, `Build vX.Y.Z (windows-latest)`, `Build vX.Y.Z (ubuntu-latest)` and `finalize` all successful. For the follow-up run triggered by the bot's version commit, expect `plan` successful with `build` and `finalize` skipped (the run view shows skipped jobs with conclusion `skipped`). For a failed run see [Recover a failed run](#recover-a-failed-run).
2. **Release is published with exactly the four assets.**

   ```bash
   gh release view vX.Y.Z --json tagName,isDraft,assets \
     --jq '{tag: .tagName, draft: .isDraft, assets: [.assets[].name] | sort}'
   ```

   Expected:

   ```json
   {"tag":"vX.Y.Z","draft":false,"assets":["fun-linux-amd64","fun-linux-amd64.sha256","fun-windows-amd64.exe","fun-windows-amd64.exe.sha256"]}
   ```

   For the newest release, `gh api repos/{owner}/{repo}/releases/latest --jq .tag_name` prints `vX.Y.Z`. Both `releases/latest/download/<asset>` and `releases/download/vX.Y.Z/<asset>` URLs resolve.
3. **Tag, version commit and `main` are consistent.**

   ```bash
   git fetch --tags --prune --prune-tags origin
   git log -1 --format='%s | %an <%ae> | %P' vX.Y.Z
   git show --stat --oneline vX.Y.Z
   git diff vX.Y.Z^ vX.Y.Z -- fun.ini
   ```

   Expected: subject `Release vX.Y.Z [skip release]`, author `github-actions[bot] <41898282+github-actions[bot]@users.noreply.github.com>`, single parent equal to the released merged commit, and a diff touching only `fun.ini` with `version = X.Y.Z`.

   Then check `main`:

   ```bash
   git fetch origin main
   git show origin/main:fun.ini | grep '^version'
   test "$(git rev-parse vX.Y.Z^{commit})" = "$(git rev-parse origin/main)"
   ```

   Expected `version = X.Y.Z`. The `test` passes when this release was the newest and its version commit was pushed to `main`. In a multi-release run only the newest release's version commit is on `main`; earlier tags in the same run are intentionally not on `main`.
4. **Checksums match.** Download the four assets to an empty directory and verify both binaries against their `.sha256` files.

   Linux/WSL:

   ```bash
   mkdir -p verify-vX.Y.Z && cd verify-vX.Y.Z
   gh release download vX.Y.Z
   sha256sum -c fun-windows-amd64.exe.sha256
   sha256sum -c fun-linux-amd64.sha256
   ```

   Both must print `OK`. On Windows (PowerShell):

   ```powershell
   New-Item -ItemType Directory -Force verify-vX.Y.Z | Out-Null
   Set-Location verify-vX.Y.Z
   gh release download vX.Y.Z
   foreach ($name in "fun-windows-amd64.exe","fun-linux-amd64") {
     $expected = (Get-Content ".\$name.sha256" -Raw).Trim().Split()[0]
     $actual = (Get-FileHash ".\$name" -Algorithm SHA256).Hash.ToLower()
     if ($actual -ne $expected) { throw "SHA-256 mismatch for $name" }
     "SHA-256 OK: $name"
   }
   ```

   Alternatively use the user-facing verification commands in the repository README (PowerShell/.NET SHA-256 on Windows and `sha256sum` on Linux).
5. **`fun version` prints the tag.** From the directory with the downloaded assets, run the binaries directly:

   ```bash
   chmod +x fun-linux-amd64
   ./fun-linux-amd64 version
   ./fun-linux-amd64 --version
   ```

   Windows: `.\fun-windows-amd64.exe version` (and `--version`). Each command exits 0 and prints `fun vX.Y.Z` on the first line and `Built with fundamental library v<fundamental-version>` on the second line (for example `Built with fundamental library v0.3.1`), followed by the feature lines. `version` and `--version` produce identical output.
6. **Smoke test on a clean machine.** On a clean Windows machine and in a clean Linux container with no repository checkout and no `vendor/` directory, install the release into a directory of your choice using the README's one-line command (the tagged URL form for `vX.Y.Z`, or `latest` for the newest release), verify its checksum with the README step, and confirm `fun version` prints `fun vX.Y.Z`. From that directory (the one containing `fun`/`fun.exe`), create and enter a fresh empty project directory and run:

   Linux:

   ```bash
   mkdir fun-smoke && cd fun-smoke
   ../fun version
   ../fun init
   ../fun build
   ../fun test
   ```

   Windows (PowerShell):

   ```powershell
   New-Item -ItemType Directory fun-smoke | Out-Null
   Set-Location fun-smoke
   ..\fun.exe version
   ..\fun.exe init
   ..\fun.exe build
   ..\fun.exe test
   ```

   All commands must exit 0; `fun init` downloads the fundamental dependency pinned by the scaffolded project (network required), and `fun build` and `fun test` succeed from the fresh project. Run this on both platforms for every release you publish.

## Roll back a release

Rollback is manual. The workflow never deletes or moves releases or tags, and the `main` ruleset blocks force-pushing or deleting `main`; the workflow never force-pushes or rebases, so a version commit that already reached `main` cannot be removed or rewritten. Choose one of these two options:

- **Yank the release page only (keep the tag).** `gh release delete vX.Y.Z --yes` removes the GitHub Release page and its assets. The tag `vX.Y.Z` remains, so `releases/latest` falls back to the previous published release, the tag still covers the released commit, and numbering continues from `vX.Y.Z` (the next merged PR bumps from it). The commit is not released again.
- **Delete the release and the tag.** `gh release delete vX.Y.Z --yes --cleanup-tag` deletes the GitHub Release and also deletes the tag. If no release exists for the tag, delete the tag directly with `git push origin :refs/tags/vX.Y.Z`. Then refresh locally with `git fetch --tags --prune --prune-tags origin` (or remove a stale local tag with `git tag -d vX.Y.Z`).

### How the next release is numbered

The next push plans from the highest remaining SemVer `vX.Y.Z` tag, which is both the version base and the candidate boundary:

- If the deleted tag was the highest tag, the base falls back to the previous highest SemVer tag, or to `0.0.0` when none remains. The next `major/*`, `feature/*` or other PR is bumped from that remaining base (for example deleting `v0.2.0` while `v0.1.0` remains makes the next `feature/*` release `v0.2.0` again).
- Deleting a tag that is not the highest does not change the base or boundary; the highest tag still covers all earlier history.
- Because the deleted tag no longer covers its commit, the next plan treats that commit as unreleased again and assigns it a version in the same sequence: the bot's own `Release vX.Y.Z [skip release]` version commit is skipped because its subject line contains the marker, but its parent (the merged PR commit) is not. Once a newer tag exists, that older commit is behind the highest tag and is never released separately again.
- History is not rewritten. If the deleted release's version commit had already been fast-forwarded to `main`, it stays in `main` history and `fun.ini` on `main` still shows the deleted version until the next release's version commit replaces the version line. To ship a fix, merge a revert or fix PR normally; do not force-push, reset or hand-edit `main` (the ruleset rejects direct and non-fast-forward pushes; its single `DeployKey` bypass actor applies to every repository deploy key, so `release-finalize` must remain the only deploy key and is the one used by the finalize checkout for the fast-forward release push).

## Skip a release

Add `[skip release]` to the commit subject line or on a line by itself in the commit message before merging. For a squash merge, the commit subject line is the pull request title (the default squash commit subject), so you can add the marker to the PR title; alternatively edit the commit message when squash-merging to put the marker on a standalone line.

The marker is recognized in only two places:

- **Subject line:** the first line of the commit message (the PR title for a squash merge) contains the literal substring `[skip release]`.
- **Standalone line:** any commit-message line whose content trimmed of leading and trailing whitespace equals `[skip release]` exactly.

Mentioning `[skip release]` in body prose or backticks (for example while documenting how to skip a release) does not skip the commit, unless a body line's whitespace-trimmed content equals `[skip release]` exactly or the subject line contains the marker.

- A commit matching either rule is skipped: it gets no version, tag, version commit or GitHub Release and does not advance the version sequence for other commits.
- A push that plans zero releases (for example only skipped commits) succeeds in `plan`; `build` and `finalize` are skipped.
- The bot's own `Release vX.Y.Z [skip release]` version commits contain the marker in their subject line, so they are never released themselves and the extra run they trigger plans zero releases.
- Once a later commit has been tagged, an earlier skipped commit lies behind the highest tag and is never released on its own.
- `[skip release]` cannot be added to an already-merged commit without rewriting `main`, which the ruleset blocks; decide before merging.
- **Contributors documenting the marker:** do not put a literal `[skip release]` in a PR title or on a standalone line (whitespace-trimmed content equal to `[skip release]`) in a PR description/squash-merge commit body unless you intend to skip the release. Both still skip the release (the PR title becomes the squash-merge subject line and the PR description becomes the squash-merge commit body), the same failure class as issue #25.

## Recover a failed run

Finalization is idempotent: an existing `vX.Y.Z` tag and version commit are reused, never duplicated; an existing published release is a no-op; an existing draft release is published or completed; and `main` is updated only after publication succeeds and only fast-forward. Workflow artifacts belong to the workflow run (`GITHUB_RUN_ID`) and remain visible across attempts; uploads use `overwrite: true`, so a re-run can re-upload the same artifact name.

Inspect the failure first:

```bash
gh run list --workflow release.yml --branch main --limit 10
gh run view <run-id> --log-failed
```

### Re-run modes

- **Re-run failed jobs** (`gh run rerun <run-id> --failed`, or "Re-run failed jobs" on the run page): reuses the original plan output and re-runs only failed jobs. Use it for a transient failure or after fixing the cause of a failed build leg or publication failure. For a failed build leg, the other platform's artifact from the earlier attempt is still in the run, and the re-run leg uploads its artifact so finalize can complete the release.
- **Re-run all jobs** (`gh run rerun <run-id>`, or "Re-run all jobs" on the run page): re-runs `plan` as well. The `plan` checkout has no explicit `ref`, so it checks out the run's original triggering commit; the re-run replans that original commit against the tags fetched now, skips already-tagged commits, and may emit a dangling-tag retry based on the live `main` tip. It does not include commits merged after the original run, because those are planned by their own push-triggered run. Use it when the original plan output is stale against the current tags.
- **Re-run after completion** creates no new version commit or tag; a published release is left unchanged.

### Failed build or smoke test (unreleased commit)

The run ends non-zero and lists `Unreleased commits: <sha> <subject> (missing artifacts for vX.Y.Z)`. That commit has no version commit, no tag and no `main` push; later planned commits in the same run continue normally.

- If no later commit has been tagged, fix the cause and re-run failed jobs or all jobs. A failed-jobs re-run retries the existing plan entry with the same planned version; an all-jobs re-run replans the original commit against the current tags and yields the same version (versions are derived from tags, PR branch names and commit order).
- If a later commit was already tagged, the failed commit is behind that higher tag and is not released on its own; its changes ship inside the later release. A failed-jobs re-run with the stale plan skips it as already covered by the higher tag without failing; an all-jobs re-run does not plan it at all. Do not try to release it late.

### Publication failure after the tag was pushed

The run ends non-zero with a separate `Release publication failures: vX.Y.Z <commit> (release publication failed: <reason>)` summary. The tag `vX.Y.Z` and its version commit remain, the GitHub Release may be missing, draft or incomplete, and `main` was not updated. The release remains unpublished until recovered.

- If the released commit is still the remote `main` tip, re-run failed jobs (or all jobs) of the failed run. The existing tag and version commit are reused; publication completes (an existing published release is a no-op; a draft is published or completed from the run's artifacts or, when absent, from the highest non-expired trusted `Release` push-run artifact with the version-qualified name), and `main` is fast-forwarded only after publication succeeds.
- If a draft release contains an unexpected extra asset, publication fails closed and never publishes it. Remove the extra asset or delete the draft release (`gh release delete vX.Y.Z --yes`, leaving the tag) and re-run failed jobs so the draft is recreated or completed from the four expected assets.
- `plan` on a later push emits a dangling-tag retry entry only when the tag's version commit parent is still the current remote `main` tip. Retry entries add no build matrix entries (a retry-only plan, like a skip-only plan, has `build_count` 0 and skips the `build` job; a plan with fresh releases plus retries still builds the fresh releases). A retry reuses the existing tag and version commit, rechecks publication state (published release is a no-op, a complete draft is published, or a missing/incomplete release is published from repository artifact fallback), and fast-forwards `main` only when its parent is still the tip.
  - If `main` moves between the plan and the retry's pre-publication tip recheck, the retry is skipped entirely: no release is created or published, `main` is unchanged, the existing tag and version commit are preserved, and the retry succeeds (the run exits 0 when no other entry fails).
  - If `main` moves during publication (after the pre-publication recheck) or before the `main` push, the release may already be published; only that `main` push is skipped, the tag and version commit are preserved, and the run still succeeds.
- If `main` moved past the released commit before recovery, no retry entry is emitted. The tag and version commit remain, and an unpublished release is a known cross-run orphan limitation: see manual publication below.

### Manual publication of an orphaned tag

If a tag `vX.Y.Z` exists without a published GitHub Release and `main` has moved past its version commit parent (or the run's artifacts are no longer usable), the workflow will not publish it automatically. Publish it manually with exactly the four asset names so it matches what the workflow expects:

1. Find the run that built it and download both artifacts (`vX.Y.Z-fun-windows-amd64.exe` and `vX.Y.Z-fun-linux-amd64`):

   ```bash
   gh run list --workflow release.yml --branch main --limit 20
   gh run download <run-id> --name vX.Y.Z-fun-windows-amd64.exe
   gh run download <run-id> --name vX.Y.Z-fun-linux-amd64
   ```

2. Generate checksum files in the exact format (on Linux, WSL or Git Bash, using `--text` so Git Bash writes two spaces instead of `*`):

   ```bash
   sha256sum --text fun-windows-amd64.exe > fun-windows-amd64.exe.sha256
   sha256sum --text fun-linux-amd64 > fun-linux-amd64.sha256
   ```

3. Create and publish the release for the existing tag, with notes from the merged PR (`<notes-file>`), uploading all four files:

   ```bash
   gh release create vX.Y.Z --verify-tag --title vX.Y.Z --notes-file <notes-file> \
     fun-windows-amd64.exe fun-windows-amd64.exe.sha256 \
     fun-linux-amd64 fun-linux-amd64.sha256
   ```

   If a draft release already exists for the tag, replace or add the four assets and publish it:

   ```bash
   gh release upload vX.Y.Z --clobber \
     fun-windows-amd64.exe fun-windows-amd64.exe.sha256 \
     fun-linux-amd64 fun-linux-amd64.sha256
   gh release edit vX.Y.Z --draft=false
   ```

4. If the workflow artifacts have expired, rebuild both binaries from the tagged commit on Windows and Linux, then upload the four files the same way. In a fresh checkout of an orphan tag, `fun.ini` already carries `version = X.Y.Z`, so the committed build scripts would try to bootstrap `fun`/`fun.exe` from the unpublished `vX.Y.Z` release when `vendor/fundamental` is missing, which fails. Populate `vendor/fundamental` first using a previously released `fun`/`fun.exe` (for example run that binary's `install` command in the tagged checkout), then run the committed build scripts. Before running the Windows smoke test, place a previously released `fun.exe` or the freshly built `build\fun-windows-amd64.exe` at the repository root as `fun.exe`, because `smoke-test-windows-amd64.bat` bootstraps from the unpublished `vX.Y.Z` release whenever repo-root `fun.exe` is missing. Then run the platform smoke tests. Do not force-push `main` to repair a release; the next release's version commit updates `fun.ini` on `main`.

### Mismatched existing tag

If `vX.Y.Z` already exists pointing at a commit other than the expected version commit, finalize never moves, deletes or replaces it: it records `<sha> <subject> (existing tag vX.Y.Z mismatch)` under `Unreleased commits` and exits non-zero without creating a duplicate version commit or tag. Inspect the tag (`git ls-remote --tags origin 'refs/tags/vX.Y.Z*'`, `git log -1 vX.Y.Z`). If it is genuinely wrong or obsolete, delete it manually: if a release exists for it, run `gh release delete vX.Y.Z --yes --cleanup-tag` (this deletes both the release and the tag); if no release exists, delete the tag with `git push origin :refs/tags/vX.Y.Z`. Refresh local tags with `git fetch --tags --prune --prune-tags origin` (or `git tag -d vX.Y.Z`), then re-run; remember deleting the highest tag moves the base to the previous tag (see [Roll back a release](#roll-back-a-release)). If the tag is a legitimate existing release, keep it and let the next push plan from the highest tag.
