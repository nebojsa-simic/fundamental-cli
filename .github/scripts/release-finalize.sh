#!/usr/bin/env bash
# Finalize planned releases: verify run-scoped artifacts, create version commits
# and tags, push tags, and fast-forward main only when safe.
#
# Inputs (environment):
#   RELEASES            JSON array emitted by release-plan.sh
#   GITHUB_REPOSITORY   owner/repo for the run-artifacts API call
#   GITHUB_RUN_ID       workflow run id (artifacts are scoped to this run)
#   GH_TOKEN            GitHub token for gh api (supplied by the workflow)
set -euo pipefail

fail() {
    echo "error: $*" >&2
    exit 1
}

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
set_version_script="$script_dir/set-fun-ini-version.sh"
version_commit_script="$script_dir/release-version-commit.sh"
[ -f "$set_version_script" ] || fail "missing helper script: $set_version_script"
[ -f "$version_commit_script" ] || fail "missing helper script: $version_commit_script"

workdir="$(mktemp -d)"
trap 'rm -rf "$workdir"' EXIT

is_semver() {
    [[ "$1" =~ ^[0-9]{1,18}\.[0-9]{1,18}\.[0-9]{1,18}$ ]]
}

is_sha() {
    [[ "$1" =~ ^([0-9a-f]{40}|[0-9a-f]{64})$ ]]
}

tag_exists() {
    git show-ref --verify --quiet "refs/tags/$1"
}

tag_target_commit() {
    git rev-list -n 1 "refs/tags/$1" 2>/dev/null || true
}

remote_main_tip() {
    local line
    if ! line="$(git ls-remote origin refs/heads/main 2>/dev/null)"; then
        echo "error: failed to query remote main tip (git ls-remote origin refs/heads/main)" >&2
        return 1
    fi
    printf '%s\n' "$line" | awk 'NR == 1 {print $1}'
}

compare_versions() {
    # Prints 1 when $1 > $2 (SemVer X.Y.Z), otherwise 0.
    local a="$1" b="$2"
    local a1 a2 a3 b1 b2 b3
    IFS=. read -r a1 a2 a3 <<< "$a"
    IFS=. read -r b1 b2 b3 <<< "$b"
    a1=$((10#$a1)); a2=$((10#$a2)); a3=$((10#$a3))
    b1=$((10#$b1)); b2=$((10#$b2)); b3=$((10#$b3))
    if (( a1 > b1 || (a1 == b1 && (a2 > b2 || (a2 == b2 && a3 > b3))) )); then
        printf '1'
    else
        printf '0'
    fi
}

is_covered_by_higher_release() {
    local planned="$1" tag v
    while IFS= read -r tag; do
        [ -n "$tag" ] || continue
        [[ "$tag" =~ ^v([0-9]{1,18}\.[0-9]{1,18}\.[0-9]{1,18})$ ]] || continue
        v="${tag#v}"
        if [ "$(compare_versions "$v" "$planned")" = "1" ]; then
            return 0
        fi
    done < <(git tag -l 'v*')
    return 1
}

is_matching_version_commit() {
    local tag_commit="$1" released="$2" version="$3"
    [ -n "$tag_commit" ] || return 1
    bash "$version_commit_script" "$released" "$version" "$tag_commit" >/dev/null 2>&1
}

create_version_commit() {
    local released="$1" version="$2"
    local ini_file="$workdir/fun.ini"
    local tree_file="$workdir/tree.txt"
    local new_blob new_tree new_commit
    local tree_listing meta path mode type sha found=0

    git show "${released}:fun.ini" > "$ini_file" 2>/dev/null || return 1
    bash "$set_version_script" "$ini_file" "$version" >/dev/null 2>&1 || return 1
    new_blob="$(git hash-object -w "$ini_file")" || return 1

    tree_listing="$(git ls-tree "$released")" || return 1
    : > "$tree_file" || return 1
    while IFS=$'\t' read -r meta path; do
        [ -n "$meta" ] || continue
        read -r mode type sha <<< "$meta" || return 1
        if [ "$path" = "fun.ini" ]; then
            [ "$type" = "blob" ] || return 1
            printf '%s %s %s\t%s\n' "$mode" "$type" "$new_blob" "$path" >> "$tree_file" || return 1
            found=1
        else
            printf '%s %s %s\t%s\n' "$mode" "$type" "$sha" "$path" >> "$tree_file" || return 1
        fi
    done <<< "$tree_listing"
    [ "$found" -eq 1 ] || return 1

    new_tree="$(git mktree < "$tree_file")" || return 1
    new_commit="$(GIT_AUTHOR_NAME="github-actions[bot]" \
        GIT_AUTHOR_EMAIL="41898282+github-actions[bot]@users.noreply.github.com" \
        GIT_COMMITTER_NAME="github-actions[bot]" \
        GIT_COMMITTER_EMAIL="41898282+github-actions[bot]@users.noreply.github.com" \
        git commit-tree "$new_tree" -p "$released" -m "Release v$version [skip release]")" || return 1
    printf '%s' "$new_commit"
}

artifact_names=""
artifacts_loaded=0

load_run_artifacts() {
    if [ "$artifacts_loaded" -eq 1 ]; then
        return 0
    fi
    [ -n "${GITHUB_REPOSITORY:-}" ] || fail "GITHUB_REPOSITORY is not set"
    [ -n "${GITHUB_RUN_ID:-}" ] || fail "GITHUB_RUN_ID is not set"
    local response
    if ! response="$(gh api --paginate "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts")"; then
        fail "failed to list artifacts for workflow run $GITHUB_RUN_ID"
    fi
    if ! artifact_names="$(printf '%s' "$response" | jq -r '(if type == "array" then .[] else .artifacts[]? end) | .name // empty' 2>/dev/null)"; then
        fail "invalid response while listing artifacts for workflow run $GITHUB_RUN_ID"
    fi
    artifacts_loaded=1
}

has_run_artifact() {
    local wanted="$1" name
    [ -n "$wanted" ] || return 1
    [ -n "$artifact_names" ] || return 1
    while IFS= read -r name; do
        [ "$name" = "$wanted" ] && return 0
    done <<< "$artifact_names"
    return 1
}

declare -a unreleased=()

record_unreleased() {
    local sha="$1" reason="$2" subject
    subject="$(git log -1 --format=%s "$sha" 2>/dev/null || true)"
    unreleased+=("$sha $subject ($reason)")
}

releases_json="${RELEASES:-}"
if [ -z "$releases_json" ] && [ -n "${RELEASES_FILE:-}" ] && [ -f "${RELEASES_FILE:-}" ]; then
    releases_json="$(cat "$RELEASES_FILE")"
fi
[ -n "$releases_json" ] || fail "RELEASES is not set"
printf '%s' "$releases_json" | jq -e 'type == "array"' >/dev/null 2>&1 || fail "RELEASES is not a JSON array"

plan_schema_filter='
def nosep: (contains("\n") | not) and (contains("\r") | not);
def sha: type == "string" and nosep and ((length == 40) or (length == 64)) and test("^[0-9a-f]+$");
def ver: type == "string" and nosep and test("^[0-9]{1,18}\\.[0-9]{1,18}\\.[0-9]{1,18}$");
type == "array" and all(.[];
  (type == "object") and
  (.retry | type == "boolean") and
  (.version | ver) and
  (.tag | type == "string") and
  (.tag == ("v" + .version)) and
  (.commit | sha) and
  (if .retry then (.tag_commit | sha) else (has("tag_commit") | not) end) and
  (.artifacts | type == "object") and
  (.artifacts.windows | type == "string") and
  (.artifacts.linux | type == "string") and
  (.artifacts.windows == ("v" + .version + "-fun-windows-amd64.exe")) and
  (.artifacts.linux == ("v" + .version + "-fun-linux-amd64"))
)'
printf '%s' "$releases_json" | jq -e "$plan_schema_filter" >/dev/null 2>&1 \
    || fail "RELEASES contains malformed release entries"
release_count="$(printf '%s' "$releases_json" | jq 'length')"

if ! git fetch --tags origin; then
    fail "failed to refresh tags from origin"
fi

for ((i = 0; i < release_count; i++)); do
    entry="$(printf '%s' "$releases_json" | jq -c ".[$i]")"
    retry="$(printf '%s' "$entry" | jq -r '.retry')"
    commit="$(printf '%s' "$entry" | jq -r '.commit')"
    version="$(printf '%s' "$entry" | jq -r '.version')"
    tag="$(printf '%s' "$entry" | jq -r '.tag')"

    is_semver "$version" || fail "invalid planned version '$version'"
    [ "$tag" = "v$version" ] || fail "planned tag '$tag' does not match version '$version'"
    is_sha "$commit" || fail "planned entry for $tag has invalid commit '$commit'"
    case "$retry" in
        true|false) ;;
        *) fail "planned entry for $tag has invalid retry flag: $retry" ;;
    esac

    tag_commit=""
    if [ "$retry" = "true" ]; then
        tag_commit="$(printf '%s' "$entry" | jq -r '.tag_commit // empty')"
        is_sha "$tag_commit" || fail "retry entry for $tag has invalid tag_commit '$tag_commit'"
    fi

    win_artifact="$(printf '%s' "$entry" | jq -r 'if (.artifacts | type) == "object" and (.artifacts.windows | type) == "string" then .artifacts.windows else "" end')"
    linux_artifact="$(printf '%s' "$entry" | jq -r 'if (.artifacts | type) == "object" and (.artifacts.linux | type) == "string" then .artifacts.linux else "" end')"
    if [ "$win_artifact" != "v${version}-fun-windows-amd64.exe" ] \
        || [ "$linux_artifact" != "v${version}-fun-linux-amd64" ]; then
        fail "planned entry for $tag has invalid artifact names"
    fi

    if [ "$retry" = "true" ]; then
        resolved_tag_commit="$(git rev-parse --verify "refs/tags/$tag^{commit}" 2>/dev/null || true)"
        if [ -z "$resolved_tag_commit" ] || [ "$resolved_tag_commit" != "$tag_commit" ]; then
            echo "error: retry tag $tag does not resolve to planned tag_commit $tag_commit" >&2
            record_unreleased "$commit" "retry tag $tag missing or moved"
            continue
        fi
        if ! is_matching_version_commit "$tag_commit" "$commit" "$version"; then
            echo "error: retry tag $tag is not a genuine version commit for $commit" >&2
            record_unreleased "$commit" "retry tag $tag is not a genuine version commit"
            continue
        fi
        if ! main_tip="$(remote_main_tip)"; then
            exit 1
        fi
        if [ -z "$main_tip" ] || [ "$commit" != "$main_tip" ]; then
            echo "Skipping retry for $tag: remote main is no longer the version commit parent"
            continue
        fi
        if ! git push origin "$tag_commit:refs/heads/main"; then
            echo "Skipping retry for $tag: fast-forward main push rejected"
        fi
        continue
    fi

    version_commit=""
    if tag_exists "$tag"; then
        existing_target="$(tag_target_commit "$tag")"
        resolved_target="$(git rev-parse --verify "refs/tags/$tag^{commit}" 2>/dev/null || true)"
        if [ -n "$existing_target" ] && [ "$resolved_target" = "$existing_target" ] \
            && is_matching_version_commit "$existing_target" "$commit" "$version"; then
            version_commit="$existing_target"
            echo "Reusing existing tag $tag at $version_commit"
        else
            echo "error: existing tag $tag does not point at the expected version commit for $commit" >&2
            record_unreleased "$commit" "existing tag $tag mismatch"
            continue
        fi
    else
        if is_covered_by_higher_release "$version"; then
            echo "Skipping $tag ($commit): already covered by a higher release tag"
            continue
        fi

        load_run_artifacts
        if ! has_run_artifact "$win_artifact" || ! has_run_artifact "$linux_artifact"; then
            echo "error: missing required workflow-run artifacts for $tag ($commit)" >&2
            record_unreleased "$commit" "missing artifacts for $tag"
            continue
        fi

        if ! version_commit="$(create_version_commit "$commit" "$version")"; then
            echo "error: failed to create version commit for $tag ($commit)" >&2
            record_unreleased "$commit" "failed to create version commit for $tag"
            continue
        fi
        if ! git tag "$tag" "$version_commit"; then
            echo "error: failed to create tag $tag" >&2
            record_unreleased "$commit" "failed to create tag $tag"
            continue
        fi
    fi

    if ! git push origin "refs/tags/$tag:refs/tags/$tag"; then
        echo "error: failed to push tag $tag" >&2
        record_unreleased "$commit" "failed to push tag $tag"
        continue
    fi

    if ! main_tip="$(remote_main_tip)"; then
        exit 1
    fi
    if [ -n "$main_tip" ] && [ "$main_tip" = "$commit" ]; then
        if ! git push origin "$version_commit:refs/heads/main"; then
            echo "Skipping main update for $tag: fast-forward push rejected"
        fi
    else
        echo "Skipping main update for $tag: remote main is not the released commit"
    fi
done

if [ "${#unreleased[@]}" -gt 0 ]; then
    echo "Unreleased commits:" >&2
    for item in "${unreleased[@]}"; do
        echo "  $item" >&2
    done
    exit 1
fi

echo "Release finalization complete"
