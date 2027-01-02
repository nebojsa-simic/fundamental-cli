#!/usr/bin/env bash
# Plan releases for the automatic release workflow.
#
# Inputs (environment):
#   GITHUB_EVENT_NAME  push | pull_request
#   GITHUB_SHA         commit for pull_request matrix entries (defaults to HEAD)
#   GITHUB_REPOSITORY  owner/repo for gh api PR lookups
#   GITHUB_EVENT_PATH  event JSON (push before SHA is read from .before)
#   GITHUB_OUTPUT      output file; receives count, build_count, matrix, releases
#   GH_TOKEN           GitHub token for gh api (supplied by the workflow)
#
# Emitted JSON is compact so every value can be written to GITHUB_OUTPUT directly.
set -euo pipefail

fail() {
    echo "error: $*" >&2
    exit 1
}

emit_output() {
    local key="$1" value="$2"
    if [ -n "${GITHUB_OUTPUT:-}" ]; then
        printf '%s=%s\n' "$key" "$value" >> "$GITHUB_OUTPUT"
    else
        printf '%s=%s\n' "$key" "$value"
    fi
}

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
version_commit_script="$script_dir/release-version-commit.sh"
[ -f "$version_commit_script" ] || { echo "error: missing helper script: $version_commit_script" >&2; exit 1; }

is_semver() {
    [[ "$1" =~ ^[0-9]{1,18}\.[0-9]{1,18}\.[0-9]{1,18}$ ]]
}

tag_exists_commit() {
    git rev-list -n 1 "$1" 2>/dev/null || true
}

is_genuine_version_commit() {
    local released="$1" version="$2" tag_commit="$3"
    [ -n "$tag_commit" ] || return 1
    bash "$version_commit_script" "$released" "$version" "$tag_commit" >/dev/null 2>&1
}

# A commit is skipped when its subject line (first line, which for a squash
# merge is the PR title) contains the literal substring "[skip release]", or
# when any commit-message line equals "[skip release]" after trimming leading
# and trailing whitespace. A prose/backtick mention in the body does not skip.
has_skip_marker() {
    local sha="$1"
    local message subject line trimmed
    message="$(git log -1 --format=%B "$sha")"
    subject="${message%%$'\n'*}"
    if [[ "$subject" == *"[skip release]"* ]]; then
        return 0
    fi
    while IFS= read -r line || [ -n "$line" ]; do
        trimmed="${line#"${line%%[![:space:]]*}"}"
        trimmed="${trimmed%"${trimmed##*[![:space:]]}"}"
        if [ "$trimmed" = "[skip release]" ]; then
            return 0
        fi
    done <<< "$message"
    return 1
}

# Resolve and normalize the merged PR metadata for a commit. Fails the plan on a
# gh/API error instead of guessing a bump. PR text is kept as JSON data only.
lookup_pr() {
    local sha="$1"
    local repo="${GITHUB_REPOSITORY:-}"
    local raw normalized

    [ -n "$repo" ] || fail "GITHUB_REPOSITORY is not set"

    if ! raw="$(gh api "repos/$repo/commits/$sha/pulls" --jq '.[0] | {branch: .head.ref, pr_number: .number, pr_title: .title, pr_url: .html_url}')"; then
        fail "gh api failed while resolving the merged pull request for commit $sha"
    fi

    if [ -z "$raw" ]; then
        printf '%s' '{"branch":"","pr_number":null,"pr_title":null,"pr_url":null}'
        return 0
    fi

    if ! normalized="$(printf '%s' "$raw" | jq -c '
        def norm:
          if . == null then {branch:"", pr_number:null, pr_title:null, pr_url:null}
          elif type != "object" then error("unexpected PR lookup result")
          else
            {branch: (if (.branch // null) == null then "" else (.branch | tostring) end),
             pr_number: (if has("pr_number") then .pr_number else null end),
             pr_title: (if (.pr_title // null) == null then null else (.pr_title | tostring) end),
             pr_url: (if (.pr_url // null) == null then null else (.pr_url | tostring) end)}
          end;
        (if type == "array" then (.[0] // null) else . end) | norm
    ' 2>/dev/null)"; then
        fail "invalid PR metadata returned for commit $sha"
    fi
    [ -n "$normalized" ] || fail "empty PR metadata returned for commit $sha"
    printf '%s' "$normalized"
}

event_name="${GITHUB_EVENT_NAME:-push}"
head_sha="${GITHUB_SHA:-$(git rev-parse HEAD)}"

# Pull request runs only build github.sha (the synthetic refs/pull/N/merge commit)
# and never look up a PR branch or create releases.
if [ "$event_name" = "pull_request" ]; then
    [ -n "$head_sha" ] || fail "GITHUB_SHA is not set"
    matrix="$(jq -cn --arg commit "$head_sha" '
        {include: [
            {commit: $commit, version: "", release: false,
             os: "windows-latest", asset: "fun-windows-amd64.exe", artifact: "fun-windows-amd64.exe"},
            {commit: $commit, version: "", release: false,
             os: "ubuntu-latest", asset: "fun-linux-amd64", artifact: "fun-linux-amd64"}
        ]}')"
    releases='[]'
    emit_output count "0"
    emit_output build_count "2"
    emit_output matrix "$matrix"
    emit_output releases "$releases"
    exit 0
fi

[ "$event_name" = "push" ] || fail "unsupported GitHub event: $event_name"

# Collect valid SemVer tags vX.Y.Z (malformed v* tags are ignored). Both the
# candidate boundary and the version base use the highest SemVer tag.
valid_tags=()
while IFS= read -r tag; do
    [ -n "$tag" ] || continue
    if [[ "$tag" =~ ^v[0-9]{1,18}\.[0-9]{1,18}\.[0-9]{1,18}$ ]]; then
        valid_tags+=("$tag")
    fi
done < <(git tag -l 'v*')

highest_tag=""
highest_major=-1
highest_minor=-1
highest_patch=-1
for tag in "${valid_tags[@]}"; do
    if [[ "$tag" =~ ^v([0-9]{1,18})\.([0-9]{1,18})\.([0-9]{1,18})$ ]]; then
        m=$((10#${BASH_REMATCH[1]}))
        mi=$((10#${BASH_REMATCH[2]}))
        p=$((10#${BASH_REMATCH[3]}))
        if (( m > highest_major \
            || (m == highest_major && (mi > highest_minor \
                || (mi == highest_minor && p > highest_patch))) )); then
            highest_tag="$tag"
            highest_major="$m"
            highest_minor="$mi"
            highest_patch="$p"
        fi
    fi
done

if [ -n "$highest_tag" ]; then
    base_major="$highest_major"
    base_minor="$highest_minor"
    base_patch="$highest_patch"
else
    base_major=0
    base_minor=0
    base_patch=0
fi

# Existing vX.Y.Z tags cover their target commit and, for a version commit, its
# parent (the released commit). Those commits are never planned again.
declare -A covered=()
for tag in "${valid_tags[@]}"; do
    target="$(tag_exists_commit "refs/tags/$tag")"
    [ -n "$target" ] || continue
    covered["$target"]=1
    parent="$(git rev-list --parents -n 1 "$target" 2>/dev/null | awk 'NF == 2 {print $2}')"
    if [ -n "$parent" ] && is_genuine_version_commit "$parent" "${tag#v}" "$target"; then
        covered["$parent"]=1
    fi
done

# Candidate commits oldest to newest, mainline (first-parent) only so merged PR
# branch commits do not become separate releases.
candidates=()
if [ -n "$highest_tag" ]; then
    boundary="$(tag_exists_commit "refs/tags/$highest_tag")"
    while IFS= read -r sha; do
        [ -n "$sha" ] && candidates+=("$sha")
    done < <(git rev-list --first-parent --reverse "$boundary..HEAD")
else
    event_before=""
    if [ -n "${GITHUB_EVENT_PATH:-}" ] && [ -f "$GITHUB_EVENT_PATH" ]; then
        event_before="$(jq -r '.before // empty' "$GITHUB_EVENT_PATH" 2>/dev/null || true)"
    elif [ -n "${GITHUB_EVENT_BEFORE:-}" ]; then
        event_before="${GITHUB_EVENT_BEFORE}"
    elif [ -n "${EVENT_BEFORE:-}" ]; then
        event_before="${EVENT_BEFORE}"
    fi

    boundary=""
    if [ -n "$event_before" ] && ! [[ "$event_before" =~ ^0+$ ]]; then
        if git cat-file -e "${event_before}^{commit}" 2>/dev/null \
            && git merge-base --is-ancestor "$event_before" HEAD 2>/dev/null; then
            boundary="$event_before"
        fi
    fi

    if [ -n "$boundary" ]; then
        while IFS= read -r sha; do
            [ -n "$sha" ] && candidates+=("$sha")
        done < <(git rev-list --first-parent --reverse "$boundary..HEAD")
    else
        head_only="$(git rev-list -n 1 HEAD)"
        candidates+=("$head_only")
    fi
fi

# Query the remote main tip once; a failed query must fail the plan rather than
# silently suppressing dangling-tag retries.
if ! main_tip_line="$(git ls-remote origin refs/heads/main 2>/dev/null)"; then
    fail "failed to query remote main tip (git ls-remote origin refs/heads/main)"
fi
main_tip="$(printf '%s\n' "$main_tip_line" | awk 'NR == 1 {print $1}')"

declare -a release_entries=()
declare -a matrix_entries=()

add_matrix_entries() {
    local commit="$1" version="$2"
    local win_artifact="v${version}-fun-windows-amd64.exe"
    local linux_artifact="v${version}-fun-linux-amd64"
    matrix_entries+=("$(jq -cn --arg commit "$commit" --arg version "$version" \
        --arg win_artifact "$win_artifact" '
        {commit: $commit, version: $version, release: true,
         os: "windows-latest", asset: "fun-windows-amd64.exe", artifact: $win_artifact}')")
    matrix_entries+=("$(jq -cn --arg commit "$commit" --arg version "$version" \
        --arg linux_artifact "$linux_artifact" '
        {commit: $commit, version: $version, release: true,
         os: "ubuntu-latest", asset: "fun-linux-amd64", artifact: $linux_artifact}')")
}

make_fresh_release() {
    local commit="$1" version="$2" tag="$3" meta="$4"
    local win_artifact="v${version}-fun-windows-amd64.exe"
    local linux_artifact="v${version}-fun-linux-amd64"
    jq -cn --arg commit "$commit" --arg version "$version" --arg tag "$tag" \
        --argjson meta "$meta" \
        --arg win_artifact "$win_artifact" --arg linux_artifact "$linux_artifact" '
        {retry: false,
         commit: $commit,
         version: $version,
         tag: $tag,
         branch: $meta.branch,
         pr_number: $meta.pr_number,
         pr_title: $meta.pr_title,
         pr_url: $meta.pr_url,
         artifacts: {windows: $win_artifact, linux: $linux_artifact}}'
}

cur_major="$base_major"
cur_minor="$base_minor"
cur_patch="$base_patch"
MAX_MATRIX_JOBS=256
fresh_release_count=0

for sha in "${candidates[@]}"; do
    if [ -n "${covered[$sha]+x}" ]; then
        continue
    fi
    if has_skip_marker "$sha"; then
        continue
    fi

    meta="$(lookup_pr "$sha")"
    branch="$(printf '%s' "$meta" | jq -r '.branch')"
    case "$branch" in
        major/*)
            cur_major=$((cur_major + 1))
            cur_minor=0
            cur_patch=0
            ;;
        feature/*)
            cur_minor=$((cur_minor + 1))
            cur_patch=0
            ;;
        *)
            cur_patch=$((cur_patch + 1))
            ;;
    esac
    version="${cur_major}.${cur_minor}.${cur_patch}"
    is_semver "$version" || fail "computed invalid version '$version' for commit $sha"
    tag="v${version}"
    next_release_count=$((fresh_release_count + 1))
    if (( next_release_count * 2 > MAX_MATRIX_JOBS )); then
        fail "planned build matrix would exceed GitHub Actions' ${MAX_MATRIX_JOBS}-job limit (${next_release_count} releases x 2 platforms)"
    fi
    fresh_release_count="$next_release_count"
    release_entries+=("$(make_fresh_release "$sha" "$version" "$tag" "$meta")")
    add_matrix_entries "$sha" "$version"
done

# Dangling-tag retries: existing tag whose genuine version commit is not on
# remote main and whose parent is the current remote main tip. They have no
# build entries.
if [ -n "$main_tip" ]; then
    for tag in "${valid_tags[@]}"; do
        tag_commit="$(tag_exists_commit "refs/tags/$tag")"
        [ -n "$tag_commit" ] || continue
        parents_line="$(git rev-list --parents -n 1 "$tag_commit" 2>/dev/null || true)"
        read -r -a parent_fields <<< "$parents_line"
        [ "${#parent_fields[@]}" -eq 2 ] || continue
        parent="${parent_fields[1]}"
        [ "$parent" = "$main_tip" ] || continue
        if git merge-base --is-ancestor "$tag_commit" "$main_tip" 2>/dev/null; then
            continue
        fi
        version="${tag#v}"
        is_genuine_version_commit "$parent" "$version" "$tag_commit" || continue
        meta="$(lookup_pr "$parent")"
        win_artifact="v${version}-fun-windows-amd64.exe"
        linux_artifact="v${version}-fun-linux-amd64"
        release_entries+=("$(jq -cn --arg commit "$parent" --arg version "$version" \
            --arg tag "$tag" --arg tag_commit "$tag_commit" --argjson meta "$meta" \
            --arg win_artifact "$win_artifact" --arg linux_artifact "$linux_artifact" '
            {retry: true,
             commit: $commit,
             version: $version,
             tag: $tag,
             branch: $meta.branch,
             pr_number: $meta.pr_number,
             pr_title: $meta.pr_title,
             pr_url: $meta.pr_url,
             artifacts: {windows: $win_artifact, linux: $linux_artifact},
             tag_commit: $tag_commit}')")
    done
fi

if [ "${#matrix_entries[@]}" -eq 0 ]; then
    matrix='{"include":[]}'
else
    matrix="$(printf '%s\n' "${matrix_entries[@]}" | jq -cs '{include: .}')"
fi
if [ "${#release_entries[@]}" -eq 0 ]; then
    releases='[]'
else
    releases="$(printf '%s\n' "${release_entries[@]}" | jq -cs '.')"
fi

count="$(printf '%s' "$releases" | jq 'length')"
build_count="$(printf '%s' "$matrix" | jq '.include | length')"

emit_output count "$count"
emit_output build_count "$build_count"
emit_output matrix "$matrix"
emit_output releases "$releases"
