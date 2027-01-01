## Summary

<!-- What does this pull request change, and why? -->

## Branch naming and release impact

Every pull request merged into `main` is squash-merged into a single commit and released automatically. The version bump is derived from this pull request's head branch name:

- `major/*` -> **major** release (breaking changes; the release notes include a `## Breaking changes` section)
- `feature/*` -> **minor** release (new functionality, backwards compatible)
- any other branch name (`fix/*`, `chore/*`, `doc/*`, ...) -> **patch** release (fixes, docs, maintenance)

- Head branch: `<!-- e.g. feature/my-change, major/v2, fix/bug -->`
- Intended release impact: `<!-- major / minor / patch -->`

## Checklist

- [ ] The head branch name matches the intended release impact (`major/*` = major, `feature/*` = minor, anything else = patch)
- [ ] The pull request contains only the commits intended for this release (it will be squash-merged as one commit on `main`)
- [ ] Required checks pass (`plan`, `Build (windows-latest)`, `Build (ubuntu-latest)`)
- [ ] Breaking changes are described above and the branch uses `major/*` when applicable
