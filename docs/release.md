# Release runbook

## Branch naming and version bumps

Release versions are derived from the head branch name of the pull request that produced the commit on `main`. Every pull request is squash-merged into exactly one commit and triggers one automatic release, so the branch name determines the version bump:

- `major/*` branches bump **major** (breaking changes; the release notes include a `## Breaking changes` section).
- `feature/*` branches bump **minor**.
- Any other branch name (`fix/*`, `chore/*`, `doc/*`, or an unrecognized prefix) bumps **patch**.
