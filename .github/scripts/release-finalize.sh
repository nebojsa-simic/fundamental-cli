#!/usr/bin/env bash
# Finalize planned releases: verify run-scoped artifacts, create version commits
# and tags, push tags, publish GitHub Releases (draft -> upload -> verify ->
# publish), and fast-forward main only after publication succeeds.
#
# Inputs (environment):
#   RELEASES            JSON array emitted by release-plan.sh
#   GITHUB_REPOSITORY   owner/repo for GitHub API calls
#   GITHUB_RUN_ID       workflow run id (artifacts are scoped to this run)
#   GH_TOKEN            GitHub token for gh api/release commands (supplied by the workflow)
#   ARTIFACTS_DIR       local downloaded artifacts root (default: artifacts)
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

ARTIFACTS_DIR="${ARTIFACTS_DIR:-artifacts}"

# Single source of truth for the two binaries and their four release assets.
EXPECTED_BINARIES=(fun-windows-amd64.exe fun-linux-amd64)
EXPECTED_ASSETS=()
for binary in "${EXPECTED_BINARIES[@]}"; do
    EXPECTED_ASSETS+=("$binary" "$binary.sha256")
done
EXPECTED_ASSETS_JSON="$(printf '%s\n' "${EXPECTED_ASSETS[@]}" | jq -R . | jq -sc .)"
unset binary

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
declare -a publication_failures=()

record_unreleased() {
    local sha="$1" reason="$2" subject
    subject="$(git log -1 --format=%s "$sha" 2>/dev/null || true)"
    unreleased+=("$sha $subject ($reason)")
}

record_publication_failure() {
    local tag="$1" commit="$2" reason="$3"
    reason="$(printf '%s' "$reason" | tr '\r\n' '  ')"
    publication_failures+=("$tag $commit (release publication failed: $reason)")
}

# ---------------------------------------------------------------------------
# GitHub Release publication
# ---------------------------------------------------------------------------

publication_error=""
pub_fail() {
    publication_error="$*"
    return 1
}

# Look up the target release in the authenticated paginated releases listing.
# Drafts are invisible to the release-by-tag endpoint, so only the listing is
# used: `gh api --paginate --slurp` yields an outer array of page arrays. The
# raw output must be non-empty valid JSON, the outer value and every page must
# be arrays, and every entry on every page must be an object with a non-empty
# string tag_name, boolean draft and an assets array of objects with string
# name. Duplicate entries for the target tag fail closed. A well-formed listing
# with no matching tag_name (including [] and [[]]) is a missing release.
# Returns 0 on success (setting release_lookup_state to found/missing and
# release_lookup_json to the matched release object), 1 on listing command
# failure, and 2 on empty/malformed/invalid listing output.
release_lookup_state=""
release_lookup_json=""
release_lookup() {
    local tag="$1" raw result state
    release_lookup_state=""
    release_lookup_json=""
    if ! raw="$(gh api --paginate --slurp "repos/$GITHUB_REPOSITORY/releases?per_page=100" 2>/dev/null)"; then
        return 1
    fi
    raw="$(printf '%s' "$raw" | tr -d '\r')"
    if [ -z "$raw" ]; then
        return 2
    fi
    if ! result="$(printf '%s' "$raw" | jq -e -s --arg tag "$tag" '
        if length != 1 then error("expected one JSON value") else .[0] end
        | if type != "array" then error("release listing is not an array") else . end
        | if (all(.[]; type == "array") | not) then error("release listing page is not an array") else . end
        | [ .[] | .[] ]
        | map(
            if type != "object"
               or (.tag_name | type) != "string" or (.tag_name | length) == 0
               or (.draft | type) != "boolean"
               or (.assets | type) != "array"
               or (all(.assets[]; type == "object" and (.name | type) == "string") | not)
            then error("invalid release listing entry")
            else . end)
        | map(select(.tag_name == $tag))
        | if length == 0 then {state: "missing"}
          elif length > 1 then error("duplicate release entries for tag")
          else {state: "found", release: .[0]} end
    ' 2>/dev/null)"; then
        return 2
    fi
    if ! state="$(printf '%s' "$result" | jq -r '.state' 2>/dev/null)"; then
        return 2
    fi
    case "$state" in
        missing)
            release_lookup_state="missing"
            ;;
        found)
            release_lookup_state="found"
            if ! release_lookup_json="$(printf '%s' "$result" | jq -c '.release' 2>/dev/null)"; then
                release_lookup_state=""
                return 2
            fi
            if [ -z "$release_lookup_json" ]; then
                release_lookup_state=""
                return 2
            fi
            ;;
        *)
            return 2
            ;;
    esac
    return 0
}

stage_asset() {
    local artifact="$1" asset="$2" staging_dir="$3"
    local local_path="$ARTIFACTS_DIR/$artifact/$asset"
    local response candidates candidate artifact_id run_id run_response run_trust trusted_run_id dl_dir

    if [ -f "$local_path" ]; then
        if ! cp "$local_path" "$staging_dir/$asset"; then
            pub_fail "failed to stage local artifact $asset for $artifact"
            return 1
        fi
        return 0
    fi

    if ! response="$(gh api --paginate "repos/$GITHUB_REPOSITORY/actions/artifacts?name=$artifact&per_page=100" 2>/dev/null)"; then
        pub_fail "repository artifact lookup failed for $artifact"
        return 1
    fi
    if ! candidates="$(printf '%s' "$response" | jq -s -r '
        if length == 0 then error("empty artifact lookup response") else . end
        | [ .[] | if type == "array" then .[]
                elif (type == "object" and (.artifacts | type) == "array") then .artifacts[]
                else error("unexpected artifact lookup response") end ]
        | map(if type != "object" then error("unexpected artifact entry") else . end)
        | map(select((.expired == false)
            and ((.id | type) == "number")
            and ((.workflow_run | type) == "object")
            and ((.workflow_run.id | type) == "number")
            and (.workflow_run.head_branch == "main")
            and ((.workflow_run.repository_id | type) == "number")
            and ((.workflow_run.head_repository_id | type) == "number")
            and (.workflow_run.repository_id == .workflow_run.head_repository_id)))
        | sort_by(.id) | reverse
        | .[] | "\(.id) \(.workflow_run.id)"
    ' 2>/dev/null)"; then
        pub_fail "invalid repository artifact lookup response for $artifact"
        return 1
    fi

    trusted_run_id=""
    while IFS= read -r candidate; do
        [ -n "$candidate" ] || continue
        read -r artifact_id run_id <<< "$candidate"
        if ! [[ "$run_id" =~ ^[0-9]+$ ]]; then
            pub_fail "invalid workflow run id for repository artifact $artifact"
            return 1
        fi
        if ! run_response="$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$run_id" 2>/dev/null)"; then
            pub_fail "failed to verify workflow run $run_id for $artifact"
            return 1
        fi
        if ! run_trust="$(printf '%s' "$run_response" | jq -r '
            if type != "object"
               or (.event | type) != "string"
               or (.head_branch | type) != "string"
               or (.path | type) != "string"
               or (.repository | type) != "object"
               or (.repository.id | type) != "number"
               or (.head_repository | type) != "object"
               or (.head_repository.id | type) != "number"
            then error("malformed workflow run response")
            else
                ((.event == "push")
                 and (.head_branch == "main")
                 and (.path == ".github/workflows/release.yml")
                 and (.repository.id == .head_repository.id))
                | tostring
            end
        ' 2>/dev/null)"; then
            pub_fail "invalid workflow run response for $run_id"
            return 1
        fi
        if [ "$run_trust" = "true" ]; then
            trusted_run_id="$run_id"
            break
        fi
    done <<< "$candidates"

    if [ -z "$trusted_run_id" ]; then
        pub_fail "no trusted repository artifact found for $artifact"
        return 1
    fi
    run_id="$trusted_run_id"

    if ! dl_dir="$(mktemp -d "$workdir/download-XXXXXX")"; then
        pub_fail "failed to create download directory for $artifact"
        return 1
    fi
    if ! gh run download "$run_id" --repo "$GITHUB_REPOSITORY" --name "$artifact" --dir "$dl_dir" >/dev/null 2>&1; then
        rm -rf "$dl_dir"
        pub_fail "repository artifact download failed for $artifact"
        return 1
    fi
    if [ ! -f "$dl_dir/$asset" ]; then
        rm -rf "$dl_dir"
        pub_fail "downloaded repository artifact $artifact is missing $asset"
        return 1
    fi
    if ! cp "$dl_dir/$asset" "$staging_dir/$asset"; then
        rm -rf "$dl_dir"
        pub_fail "failed to stage downloaded repository artifact $asset"
        return 1
    fi
    rm -rf "$dl_dir"
    return 0
}

prepare_release_assets() {
    local tag="$1" version="$2" staging_dir="$3"
    local binary asset digest checksum_file

    rm -rf "$staging_dir"
    if ! mkdir -p "$staging_dir"; then
        pub_fail "failed to create staging directory for $tag"
        return 1
    fi
    for binary in "${EXPECTED_BINARIES[@]}"; do
        stage_asset "v${version}-${binary}" "$binary" "$staging_dir" || return 1
    done

    for binary in "${EXPECTED_BINARIES[@]}"; do
        asset="$binary"
        if ! digest="$(sha256sum "$staging_dir/$asset" | awk '{print $1}')"; then
            pub_fail "failed to compute checksum for $asset"
            return 1
        fi
        if ! [[ "$digest" =~ ^[0-9a-f]{64}$ ]]; then
            pub_fail "invalid checksum computed for $asset"
            return 1
        fi
        checksum_file="$staging_dir/$asset.sha256"
        if ! printf '%s  %s\n' "$digest" "$asset" > "$checksum_file"; then
            pub_fail "failed to write checksum file for $asset"
            return 1
        fi
        if ! (cd "$staging_dir" && sha256sum -c "$asset.sha256" >/dev/null 2>&1); then
            pub_fail "checksum verification failed for $asset"
            return 1
        fi
    done
    return 0
}

normalize_note_text() {
    printf '%s' "$1" | LC_ALL=C tr '\001-\037\177' ' '
}

escape_markdown() {
    local text="$1" out="" i c
    for ((i = 0; i < ${#text}; i++)); do
        c="${text:i:1}"
        case "$c" in
            '\'|'`'|'*'|'_'|'{'|'}'|'['|']'|'('|')'|'#'|'+'|'-'|'.'|'!'|'|'|'~'|'<'|'>')
                out+="\\$c"
                ;;
            *)
                out+="$c"
                ;;
        esac
    done
    printf '%s' "$out"
}

write_release_notes() {
    local commit="$1" version="$2" branch="$3" pr_number="$4" pr_title="$5" pr_url="$6" notes_file="$7"
    local subject short url sanitized_title sanitized_subject

    if [ -n "$pr_number" ]; then
        if [ -z "$pr_title" ] || [ -z "$pr_url" ]; then
            pub_fail "planned entry for v$version has incomplete pull request metadata"
            return 1
        fi
        if ! sanitized_title="$(normalize_note_text "$pr_title")"; then
            pub_fail "failed to sanitize release notes for v$version"
            return 1
        fi
        sanitized_title="$(escape_markdown "$sanitized_title")"
        if ! {
            printf '## %s\n\nMerged pull request #%s: %s\n' "$sanitized_title" "$pr_number" "$pr_url"
            case "$branch" in
                major/*)
                    printf '\n## Breaking changes\n- #%s %s (%s)\n' "$pr_number" "$sanitized_title" "$pr_url"
                    ;;
            esac
        } > "$notes_file"; then
            pub_fail "failed to write release notes for v$version"
            return 1
        fi
        return 0
    fi

    if ! subject="$(git log -1 --format=%s "$commit" 2>/dev/null)"; then
        pub_fail "failed to read released commit subject for $commit"
        return 1
    fi
    if [ -z "$subject" ]; then
        pub_fail "empty released commit subject for $commit"
        return 1
    fi
    if ! sanitized_subject="$(normalize_note_text "$subject")"; then
        pub_fail "failed to sanitize release notes for v$version"
        return 1
    fi
    sanitized_subject="$(escape_markdown "$sanitized_subject")"
    short="${commit:0:7}"
    url="https://github.com/$GITHUB_REPOSITORY/commit/$commit"
    if ! printf '## %s\n\nReleased commit %s: %s\n' "$sanitized_subject" "$short" "$url" > "$notes_file"; then
        pub_fail "failed to write release notes for v$version"
        return 1
    fi
    return 0
}

publish_release() {
    local tag="$1" commit="$2" version="$3" branch="$4" pr_number="$5" pr_title="$6" pr_url="$7"
    local staging_dir="$workdir/publish-$tag"
    local notes_file="$workdir/notes-$tag.md"
    local release_json classification asset lookup_rc
    local -a upload_files=()

    lookup_rc=0
    release_lookup "$tag" || lookup_rc=$?
    if [ "$lookup_rc" -eq 1 ]; then
        pub_fail "release lookup failed for $tag"
        return 1
    elif [ "$lookup_rc" -ne 0 ]; then
        pub_fail "release lookup failed for $tag (invalid releases listing)"
        return 1
    fi

    if [ "$release_lookup_state" = "found" ]; then
        release_json="$release_lookup_json"
        if printf '%s' "$release_json" | jq -e '.draft == false' >/dev/null 2>&1; then
            # Existing published release: no-op without artifacts or asset verification.
            return 0
        fi
        if ! printf '%s' "$release_json" | jq -e '(.assets | type == "array") and all(.assets[]; type == "object" and (.name | type) == "string")' >/dev/null 2>&1; then
            pub_fail "release lookup returned invalid draft assets for $tag"
            return 1
        fi
        if ! classification="$(printf '%s' "$release_json" | jq -r --argjson expected "$EXPECTED_ASSETS_JSON" '
            [ .assets[].name ] as $names
            | ($names | length) as $len
            | ($names | unique | length) as $uniq
            | ($names - $expected) as $unexpected
            | ($expected - $names) as $missing
            | if ($unexpected | length) > 0 or $uniq != $len then
                "unexpected:" + (($unexpected + [if $uniq != $len then "duplicate-asset" else empty end]) | join(","))
              elif ($missing | length) == 0 then "exact"
              else "incomplete" end
        ' 2>/dev/null)"; then
            pub_fail "failed to inspect draft assets for $tag"
            return 1
        fi
        case "$classification" in
            exact)
                if ! gh release edit "$tag" --repo "$GITHUB_REPOSITORY" --draft=false >/dev/null 2>&1; then
                    pub_fail "failed to publish draft release for $tag"
                    return 1
                fi
                return 0
                ;;
            incomplete)
                ;;
            unexpected:*)
                pub_fail "draft release for $tag has unexpected assets: ${classification#unexpected:}"
                return 1
                ;;
            *)
                pub_fail "failed to classify draft assets for $tag"
                return 1
                ;;
        esac
    fi

    if ! prepare_release_assets "$tag" "$version" "$staging_dir"; then
        return 1
    fi

    if [ "$release_lookup_state" = "missing" ]; then
        if ! write_release_notes "$commit" "$version" "$branch" "$pr_number" "$pr_title" "$pr_url" "$notes_file"; then
            return 1
        fi
        if ! gh release create "$tag" --repo "$GITHUB_REPOSITORY" --draft --verify-tag --title "$tag" --notes-file "$notes_file" >/dev/null 2>&1; then
            pub_fail "failed to create draft release for $tag"
            return 1
        fi
    fi

    for asset in "${EXPECTED_ASSETS[@]}"; do
        upload_files+=("$staging_dir/$asset")
    done
    if ! gh release upload "$tag" \
        "${upload_files[@]}" \
        --repo "$GITHUB_REPOSITORY" --clobber >/dev/null 2>&1; then
        pub_fail "failed to upload release assets for $tag"
        return 1
    fi

    # Fresh paginated releases listing lookup after upload: never reuse the
    # stale pre-upload object for exact asset verification.
    lookup_rc=0
    release_lookup "$tag" || lookup_rc=$?
    if [ "$lookup_rc" -eq 1 ]; then
        pub_fail "failed to verify release assets for $tag"
        return 1
    elif [ "$lookup_rc" -ne 0 ]; then
        pub_fail "release asset verification failed for $tag (invalid releases listing)"
        return 1
    fi
    if [ "$release_lookup_state" != "found" ]; then
        pub_fail "release asset verification failed for $tag (release missing from listing)"
        return 1
    fi
    release_json="$release_lookup_json"
    if ! printf '%s' "$release_json" | jq -e --argjson expected "$EXPECTED_ASSETS_JSON" '
        type == "object" and
        (.assets | type == "array") and
        all(.assets[]; type == "object" and (.name | type) == "string") and
        ([.assets[].name] | sort) == ($expected | sort)
    ' >/dev/null 2>&1; then
        pub_fail "release asset verification failed for $tag (expected exactly the four release assets)"
        return 1
    fi

    if ! gh release edit "$tag" --repo "$GITHUB_REPOSITORY" --draft=false >/dev/null 2>&1; then
        pub_fail "failed to publish release for $tag"
        return 1
    fi
    return 0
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
  (.artifacts.windows == ("v" + .version + "-" + $win_asset)) and
  (.artifacts.linux == ("v" + .version + "-" + $linux_asset))
)'
printf '%s' "$releases_json" | jq -e \
    --arg win_asset "${EXPECTED_BINARIES[0]}" \
    --arg linux_asset "${EXPECTED_BINARIES[1]}" \
    "$plan_schema_filter" >/dev/null 2>&1 \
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
    branch="$(printf '%s' "$entry" | jq -r 'if (.branch // null) == null then "" else (.branch | tostring) end')"
    pr_number="$(printf '%s' "$entry" | jq -r 'if (.pr_number // null) == null then "" else (.pr_number | tostring) end')"
    pr_title="$(printf '%s' "$entry" | jq -r 'if (.pr_title // null) == null then "" else (.pr_title | tostring) end')"
    pr_url="$(printf '%s' "$entry" | jq -r 'if (.pr_url // null) == null then "" else (.pr_url | tostring) end')"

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
    expected_win_artifact="v${version}-${EXPECTED_BINARIES[0]}"
    expected_linux_artifact="v${version}-${EXPECTED_BINARIES[1]}"
    if [ "$win_artifact" != "$expected_win_artifact" ] \
        || [ "$linux_artifact" != "$expected_linux_artifact" ]; then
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
        publication_error=""
        if ! publish_release "$tag" "$commit" "$version" "$branch" "$pr_number" "$pr_title" "$pr_url"; then
            echo "error: release publication failed for $tag ($commit): $publication_error" >&2
            record_publication_failure "$tag" "$commit" "$publication_error"
            continue
        fi
        if ! main_tip="$(remote_main_tip)"; then
            exit 1
        fi
        if [ -z "$main_tip" ] || [ "$commit" != "$main_tip" ]; then
            echo "Skipping retry main update for $tag: remote main moved during publication"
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

    publication_error=""
    if ! publish_release "$tag" "$commit" "$version" "$branch" "$pr_number" "$pr_title" "$pr_url"; then
        echo "error: release publication failed for $tag ($commit): $publication_error" >&2
        record_publication_failure "$tag" "$commit" "$publication_error"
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

exit_status=0
if [ "${#unreleased[@]}" -gt 0 ]; then
    echo "Unreleased commits:" >&2
    for item in "${unreleased[@]}"; do
        echo "  $item" >&2
    done
    exit_status=1
fi
if [ "${#publication_failures[@]}" -gt 0 ]; then
    echo "Release publication failures:" >&2
    for item in "${publication_failures[@]}"; do
        echo "  $item" >&2
    done
    exit_status=1
fi
[ "$exit_status" -eq 0 ] || exit 1

echo "Release finalization complete"
