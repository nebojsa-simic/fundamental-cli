## ADDED Requirements

### Requirement: Every merged commit is released automatically
The release workflow SHALL build, test and publish a GitHub Release for each commit that arrives on `main` through a pull request, one release per commit, in commit order.

#### Scenario: Single PR merged
- **WHEN** a pull request is squash-merged into `main`
- **THEN** the workflow run triggered by that push creates exactly one release for that commit

#### Scenario: Several unreleased commits
- **WHEN** a run starts and more than one releasable commit exists since the last tag (for example after several merges close together, or after a canceled run)
- **THEN** the workflow creates one release per commit, processed oldest to newest, each with its own version and notes

#### Scenario: Commit with skip marker
- **WHEN** a commit whose message contains `[skip release]` lands on `main`
- **THEN** no release is created for that commit and it does not affect the version of later releases

### Requirement: Version bump follows the PR branch name
The workflow SHALL determine the bump level of a commit from the head branch name of the pull request that produced it.

#### Scenario: Feature branch
- **WHEN** the pull request head branch starts with `feature/`
- **THEN** the minor version is bumped

#### Scenario: Major branch
- **WHEN** the pull request head branch starts with `major/`
- **THEN** the major version is bumped

#### Scenario: Any other branch
- **WHEN** the pull request head branch has any other prefix (`fix/`, `chore/`, `doc/`, or an unrecognized name) or the commit has no associated pull request
- **THEN** the patch version is bumped

#### Scenario: First release
- **WHEN** no release tag exists yet
- **THEN** the base version is `0.0.0` and the bump rule is applied (a `feature/*` PR yields `v0.1.0`)

### Requirement: Each release is a version commit
For every released commit the workflow SHALL create a commit on top of it that sets the new version in `fun.ini`, with a message that starts with `Release vX.Y.Z` and contains `[skip release]`. The tag `vX.Y.Z` SHALL point at that version commit and the released binaries SHALL be built from its tree.

#### Scenario: Tagged tree carries the version
- **WHEN** release `vX.Y.Z` has been created
- **THEN** the commit tagged `vX.Y.Z` contains `version = X.Y.Z` in `fun.ini` and its parent is the merged commit the release belongs to

#### Scenario: Version commit is not released
- **WHEN** a later run lists commits since the last tag
- **THEN** version commits are never released themselves

### Requirement: main is updated fast-forward-only
After a release is published, the workflow SHALL push the version commit to `main` only when the released commit is the current tip of `main`, and only as a fast-forward push. A rejected push SHALL be skipped without failing the run.

#### Scenario: Released commit is the tip
- **WHEN** release `vX.Y.Z` for the tip commit of `main` has been published
- **THEN** `main` advances by one commit (`Release vX.Y.Z [skip release]`) whose only change is the `fun.ini` version

#### Scenario: main moved during the build
- **WHEN** another commit was merged to `main` while a release was being built
- **THEN** no push to `main` happens for that release, the run continues, and the version commit remains reachable through its tag

#### Scenario: Next run catches up
- **WHEN** a later run releases the newest commit on `main`
- **THEN** `main` is advanced to that release's version commit and `fun.ini` on `main` equals the latest tag

#### Scenario: Failed release leaves main untouched
- **WHEN** a commit's build or smoke test fails
- **THEN** no version commit for it is pushed to `main` and `fun.ini` on `main` still shows the previous version

#### Scenario: No history rewriting
- **WHEN** the workflow updates `main` or pushes tags
- **THEN** it never force-pushes or rebases

### Requirement: Failed runs can be re-run safely
The release step SHALL be idempotent so that a re-run completes an interrupted release instead of creating another version.

#### Scenario: Re-run after partial failure
- **WHEN** the workflow is re-run after it failed after the tag was created but before the release was published
- **THEN** the release for the existing tag is published and no additional version is created

### Requirement: A commit that cannot be built is skipped
A commit whose build or smoke test fails SHALL NOT be tagged or released. The run SHALL continue with the following commits and finish as failed, listing the commits that were not released.

#### Scenario: Broken commit in the middle
- **WHEN** commits A, B and C are unreleased and B fails its smoke test
- **THEN** A and C are released, B is not, and the run is reported as failed naming B

#### Scenario: Skipped commit is never released late
- **WHEN** a later commit has already been released
- **THEN** an earlier skipped commit is not released on its own, so release versions stay in commit order and `latest` points at the newest commit

#### Scenario: Retry before anything newer is released
- **WHEN** the workflow is re-run after a failure caused by the build environment and no later commit has been released
- **THEN** the commit is attempted again

### Requirement: main accepts changes only through pull requests
The `main` branch SHALL be configured to accept changes only via squash-merged pull requests, with the release bot as the only identity allowed to push directly.

#### Scenario: Direct push rejected
- **WHEN** a maintainer pushes to `main` directly
- **THEN** the push is rejected by branch protection

#### Scenario: Squash only
- **WHEN** a pull request is merged
- **THEN** exactly one commit is added to `main`
