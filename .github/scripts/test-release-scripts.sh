#!/usr/bin/env bash
# CI-exercised tests for the release scripts using local git repos, local bare
# remotes and a stub `gh` on PATH. Uses only bash, git and jq (as on runners).
set -euo pipefail

SCRIPTS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TMP_ROOT="$(mktemp -d)"
trap 'rm -rf "$TMP_ROOT"' EXIT

BIN_DIR="$TMP_ROOT/bin"
mkdir -p "$BIN_DIR"
cat > "$BIN_DIR/gh" <<'STUB'
#!/usr/bin/env bash
set -euo pipefail
if [ -n "${STUB_GH_LOG:-}" ]; then
    printf '%s\n' "$*" >> "$STUB_GH_LOG"
fi

state_dir="${STUB_GH_STATE_DIR:-}"
release_state_path() { printf '%s/release-%s.json' "$state_dir" "$1"; }
release_assets_dir() { printf '%s/release-assets-%s' "$state_dir" "$1"; }

emit_listing_error_mode() {
    local mode="$1"
    case "$mode" in
        network) echo "stub gh: simulated network error" >&2; exit 1 ;;
        401) echo "stub gh: simulated release listing error (401)" >&2; exit 1 ;;
        403) echo "stub gh: simulated release listing error (403)" >&2; exit 1 ;;
        429) echo "stub gh: simulated release listing error (429)" >&2; exit 1 ;;
        500) echo "stub gh: simulated release listing error (500)" >&2; exit 1 ;;
        malformed) printf '{not valid json\n'; exit 0 ;;
        zero-byte) exit 0 ;;
        *) echo "stub gh: unknown release listing error mode $mode" >&2; exit 1 ;;
    esac
}

if [ "${1:-}" = "api" ]; then
    shift
    jq_expr=""
    include=0
    paginate=0
    slurp=0
    endpoint=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --paginate) paginate=1; shift ;;
            --paginate=true) paginate=1; shift ;;
            --paginate=false) paginate=0; shift ;;
            --slurp) slurp=1; shift ;;
            --slurp=true) slurp=1; shift ;;
            --slurp=false) slurp=0; shift ;;
            --include) include=1; shift ;;
            --include=true) include=1; shift ;;
            --include=false) include=0; shift ;;
            --jq) jq_expr="${2:-}"; shift 2 ;;
            --jq=*) jq_expr="${1#--jq=}"; shift ;;
            -*) echo "stub gh: unsupported option $1" >&2; exit 1 ;;
            *) endpoint="$1"; shift ;;
        esac
    done

    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/commits/([^/]+)/pulls$ ]]; then
        sha="${BASH_REMATCH[1]}"
        response="[]"
        if [ -n "${STUB_GH_PR_DIR:-}" ] && [ -f "$STUB_GH_PR_DIR/$sha" ]; then
            response="$(cat "$STUB_GH_PR_DIR/$sha")"
        fi
        if [ -n "$jq_expr" ]; then
            printf '%s' "$response" | jq -r "$jq_expr"
        else
            printf '%s' "$response"
        fi
        exit 0
    fi

    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/actions/runs/[^/]+/artifacts$ ]]; then
        if [ -n "${STUB_GH_ARTIFACTS_FILE:-}" ] && [ -f "$STUB_GH_ARTIFACTS_FILE" ]; then
            response="$(cat "$STUB_GH_ARTIFACTS_FILE")"
        else
            response='{"total_count":0,"artifacts":[]}'
        fi
        if [ -n "$jq_expr" ]; then
            printf '%s' "$response" | jq -r "$jq_expr"
        else
            printf '%s' "$response"
        fi
        exit 0
    fi

    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/actions/runs/([^/]+)$ ]]; then
        run_id="${BASH_REMATCH[1]}"
        if [ -n "$state_dir" ] && [ -f "$state_dir/run-error-$run_id" ]; then
            mode="$(cat "$state_dir/run-error-$run_id")"
            case "$mode" in
                network|401|403|500)
                    echo "stub gh: simulated run details error ($mode)" >&2
                    exit 1
                    ;;
                malformed) printf '{not valid json\n'; exit 0 ;;
                unexpected) printf '{"foo":"bar"}\n'; exit 0 ;;
                *) echo "stub gh: unknown run error mode $mode" >&2; exit 1 ;;
            esac
        fi
        if [ -n "${STUB_GH_RUNS_DIR:-}" ] && [ -f "$STUB_GH_RUNS_DIR/$run_id.json" ]; then
            response="$(cat "$STUB_GH_RUNS_DIR/$run_id.json")"
        else
            response="$(jq -cn --arg id "$run_id" '
                {id: (if ($id | test("^[0-9]+$")) then ($id | tonumber) else 0 end),
                 event: "push",
                 head_branch: "main",
                 path: ".github/workflows/release.yml",
                 repository: {id: 1},
                 head_repository: {id: 1}}')"
        fi
        if [ -n "$jq_expr" ]; then
            printf '%s' "$response" | jq -r "$jq_expr"
        else
            printf '%s' "$response"
        fi
        exit 0
    fi

    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/actions/artifacts\?name=([^&]+)(&.*)?$ ]]; then
        artifact_name="${BASH_REMATCH[1]}"
        response='{"total_count":0,"artifacts":[]}'
        if [ -n "$state_dir" ] && [ -f "$state_dir/repo-artifacts-pages" ]; then
            if [ "$paginate" -eq 1 ]; then
                response="$(jq -c --arg name "$artifact_name" '
                    if type != "array" or all(.[]; ((type == "object") and (.artifacts | type) == "array") | not) then error("bad pages fixture") else . end
                    | .[] | {total_count: (.artifacts | length), artifacts: (.artifacts | map(select(.name == $name)))}
                ' "$state_dir/repo-artifacts-pages")"
            else
                response="$(jq -c --arg name "$artifact_name" '
                    if type != "array" or length == 0 or (.[0] | type) != "object" or (.[0].artifacts | type) != "array" then error("bad pages fixture") else .[0] | {total_count: (.artifacts | length), artifacts: (.artifacts | map(select(.name == $name)))} end
                ' "$state_dir/repo-artifacts-pages")"
            fi
        elif [ -n "$state_dir" ] && [ -f "$state_dir/repo-artifacts-raw" ]; then
            response="$(cat "$state_dir/repo-artifacts-raw")"
        elif [ -n "${STUB_GH_REPO_ARTIFACTS_FILE:-}" ] && [ -f "$STUB_GH_REPO_ARTIFACTS_FILE" ]; then
            response="$(jq -c --arg name "$artifact_name" '
                if type != "object" or (.artifacts | type) != "array" then error("bad fixture") else . end
                | .artifacts |= map(select(.name == $name))
                | .total_count = (.artifacts | length)
            ' "$STUB_GH_REPO_ARTIFACTS_FILE")"
        fi
        if [ -n "$jq_expr" ]; then
            printf '%s' "$response" | jq -r "$jq_expr"
        else
            printf '%s' "$response"
        fi
        exit 0
    fi

    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/releases\?per_page=100$ ]]; then
        call_file="$state_dir/releases-list-call-count"
        call_n=0
        if [ -n "$state_dir" ] && [ -f "$call_file" ]; then
            call_n="$(cat "$call_file")"
        fi
        call_n=$((call_n + 1))
        if [ -n "$state_dir" ]; then
            printf '%s' "$call_n" > "$call_file"
            if [ -f "$state_dir/releases-list-error-call-$call_n" ]; then
                emit_listing_error_mode "$(cat "$state_dir/releases-list-error-call-$call_n")"
            fi
            if [ -f "$state_dir/releases-list-error" ]; then
                emit_listing_error_mode "$(cat "$state_dir/releases-list-error")"
            fi
            if [ -f "$state_dir/releases-list-raw-call-$call_n" ]; then
                cat "$state_dir/releases-list-raw-call-$call_n"
                exit 0
            fi
            for marker in "$state_dir"/uploaded-*; do
                [ -f "$marker" ] || continue
                up_tag="${marker##*/uploaded-}"
                if [ -f "$state_dir/releases-list-verify-error-$up_tag" ]; then
                    mode="$(cat "$state_dir/releases-list-verify-error-$up_tag")"
                    rm -f "$marker" "$state_dir/releases-list-verify-error-$up_tag"
                    emit_listing_error_mode "$mode"
                fi
            done
            if [ -f "$state_dir/releases-list-raw" ]; then
                cat "$state_dir/releases-list-raw"
                exit 0
            fi
        fi
        if [ -n "$state_dir" ] && [ -f "$state_dir/releases-list-pages" ]; then
            pages="$(cat "$state_dir/releases-list-pages")"
        else
            files=()
            if [ -n "$state_dir" ]; then
                for f in "$state_dir"/release-*.json; do
                    [ -f "$f" ] || continue
                    files+=("$f")
                done
            fi
            if [ "${#files[@]}" -eq 0 ]; then
                pages='[[]]'
            else
                pages="$(jq -cs '.' "${files[@]}" | jq -c '[.]')"
            fi
        fi
        if [ "$slurp" -eq 1 ]; then
            printf '%s\n' "$pages"
        else
            printf '%s\n' "$pages" | jq -c '[.[][]]'
        fi
        exit 0
    fi

    # Real GitHub returns HTTP 404 for the release-by-tag endpoint when the
    # release is a draft or does not exist; published releases return 200.
    if [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/releases/tags/([^/]+)$ ]]; then
        tag="${BASH_REMATCH[1]}"
        if [ -n "$state_dir" ] && [ -f "$(release_state_path "$tag")" ]; then
            draft_flag="$(jq -r 'if type == "object" and (.draft | type) == "boolean" then .draft else true end' "$(release_state_path "$tag")" 2>/dev/null || echo true)"
            if [ "$draft_flag" = "false" ]; then
                body="$(cat "$(release_state_path "$tag")")"
                if [ -n "$jq_expr" ]; then
                    printf '%s' "$body" | jq -r "$jq_expr"
                else
                    printf '%s\n' "$body"
                fi
                exit 0
            fi
        fi
        missing_body='{"message":"Not Found","documentation_url":"https://docs.github.com/rest/releases/releases#get-a-release-by-tag-name"}'
        if [ -n "$jq_expr" ]; then
            printf '%s' "$missing_body" | jq -r "$jq_expr"
        else
            printf '%s\n' "$missing_body"
        fi
        exit 1
    fi

    echo "stub gh: unsupported endpoint $endpoint" >&2
    exit 1
fi

if [ "${1:-}" = "release" ]; then
    shift
    [ "$#" -ge 1 ] || { echo "stub gh: missing release subcommand" >&2; exit 1; }
    sub="$1"
    shift
    case "$sub" in
        create)
            tag=""
            draft=0
            verify_tag=0
            repo=""
            title=""
            notes_file=""
            while [ "$#" -gt 0 ]; do
                case "$1" in
                    --repo) [ "$#" -ge 2 ] || exit 1; repo="$2"; shift 2 ;;
                    --draft) draft=1; shift ;;
                    --verify-tag) verify_tag=1; shift ;;
                    --title) [ "$#" -ge 2 ] || exit 1; title="$2"; shift 2 ;;
                    --notes-file) [ "$#" -ge 2 ] || exit 1; notes_file="$2"; shift 2 ;;
                    -*) echo "stub gh: unsupported release create option $1" >&2; exit 1 ;;
                    *)
                        [ -z "$tag" ] || { echo "stub gh: unexpected positional $1" >&2; exit 1; }
                        tag="$1"
                        shift
                        ;;
                esac
            done
            [ -n "$tag" ] || { echo "stub gh: release create missing tag" >&2; exit 1; }
            [ -n "$repo" ] || { echo "stub gh: release create missing --repo" >&2; exit 1; }
            [ "$draft" -eq 1 ] || { echo "stub gh: release create missing --draft" >&2; exit 1; }
            [ "$verify_tag" -eq 1 ] || { echo "stub gh: release create missing --verify-tag" >&2; exit 1; }
            [ "$title" = "$tag" ] || { echo "stub gh: release create --title must equal tag" >&2; exit 1; }
            [ -n "$notes_file" ] || { echo "stub gh: release create missing --notes-file" >&2; exit 1; }
            [ -n "$state_dir" ] || { echo "stub gh: STUB_GH_STATE_DIR not set" >&2; exit 1; }
            if [ -f "$state_dir/fail-create-$tag" ]; then
                echo "stub gh: simulated create failure" >&2
                exit 1
            fi
            state="$(release_state_path "$tag")"
            if [ -f "$state" ]; then
                echo "stub gh: release $tag already exists" >&2
                exit 1
            fi
            notes=""
            if [ -n "$notes_file" ]; then
                [ -f "$notes_file" ] || { echo "stub gh: notes file not found" >&2; exit 1; }
                notes="$(cat "$notes_file")"
            fi
            draft_bool=false
            [ "$draft" -eq 1 ] && draft_bool=true
            jq -n --arg tag "$tag" --arg title "${title:-$tag}" --argjson draft "$draft_bool" --arg notes "$notes" \
                '{tag_name: $tag, name: $title, draft: $draft, assets: [], notes: $notes}' > "$state.tmp"
            mv "$state.tmp" "$state"
            rm -rf "$(release_assets_dir "$tag")"
            mkdir -p "$(release_assets_dir "$tag")"
            exit 0
            ;;
        upload)
            tag=""
            repo=""
            clobber=0
            files=()
            while [ "$#" -gt 0 ]; do
                case "$1" in
                    --repo) [ "$#" -ge 2 ] || exit 1; repo="$2"; shift 2 ;;
                    --clobber) clobber=1; shift ;;
                    -*) echo "stub gh: unsupported release upload option $1" >&2; exit 1 ;;
                    *)
                        if [ -z "$tag" ]; then
                            tag="$1"
                        else
                            files+=("$1")
                        fi
                        shift
                        ;;
                esac
            done
            [ -n "$tag" ] || { echo "stub gh: release upload missing tag" >&2; exit 1; }
            [ -n "$repo" ] || { echo "stub gh: release upload missing --repo" >&2; exit 1; }
            [ "${#files[@]}" -gt 0 ] || { echo "stub gh: release upload missing files" >&2; exit 1; }
            if [ -f "$state_dir/fail-upload-$tag" ]; then
                echo "stub gh: simulated upload failure" >&2
                exit 1
            fi
            state="$(release_state_path "$tag")"
            [ -f "$state" ] || { echo "stub gh: release $tag not found" >&2; exit 1; }
            assets_dir="$(release_assets_dir "$tag")"
            mkdir -p "$assets_dir"
            drop=""
            if [ -f "$state_dir/drop-upload-$tag" ]; then
                drop="$(cat "$state_dir/drop-upload-$tag")"
            fi
            for f in "${files[@]}"; do
                [ -f "$f" ] || { echo "stub gh: upload file not found: $f" >&2; exit 1; }
                base="$(basename "$f")"
                if [ -n "$drop" ] && [ "$base" = "$drop" ]; then
                    continue
                fi
                exists="$(jq -r --arg n "$base" '[.assets[].name] | index($n) != null' "$state")"
                if [ "$exists" = "true" ] && [ "$clobber" -ne 1 ]; then
                    echo "stub gh: asset $base already exists and --clobber not set" >&2
                    exit 1
                fi
                cp "$f" "$assets_dir/$base"
                jq --arg n "$base" '.assets = ([.assets[] | select(.name != $n)] + [{name: $n}])' "$state" > "$state.tmp"
                mv "$state.tmp" "$state"
            done
            touch "$state_dir/uploaded-$tag"
            exit 0
            ;;
        edit)
            tag=""
            repo=""
            draft_arg=""
            while [ "$#" -gt 0 ]; do
                case "$1" in
                    --repo) [ "$#" -ge 2 ] || exit 1; repo="$2"; shift 2 ;;
                    --draft=false) draft_arg="false"; shift ;;
                    --draft=true) draft_arg="true"; shift ;;
                    --draft)
                        [ "$#" -ge 2 ] || exit 1
                        case "$2" in
                            true|false) draft_arg="$2" ;;
                            *) echo "stub gh: bad --draft value $2" >&2; exit 1 ;;
                        esac
                        shift 2
                        ;;
                    -*) echo "stub gh: unsupported release edit option $1" >&2; exit 1 ;;
                    *)
                        [ -z "$tag" ] || { echo "stub gh: unexpected positional $1" >&2; exit 1; }
                        tag="$1"
                        shift
                        ;;
                esac
            done
            [ -n "$tag" ] || { echo "stub gh: release edit missing tag" >&2; exit 1; }
            [ -n "$repo" ] || { echo "stub gh: release edit missing --repo" >&2; exit 1; }
            if [ -f "$state_dir/fail-edit-$tag" ]; then
                echo "stub gh: simulated edit failure" >&2
                exit 1
            fi
            state="$(release_state_path "$tag")"
            [ -f "$state" ] || { echo "stub gh: release $tag not found" >&2; exit 1; }
            if [ -n "$draft_arg" ]; then
                jq --argjson d "$draft_arg" '.draft = $d' "$state" > "$state.tmp"
                mv "$state.tmp" "$state"
            fi
            if [ "$draft_arg" = "false" ] && [ -n "${STUB_GH_AFTER_PUBLISH_GIT_DIR:-}" ] && [ -n "${STUB_GH_AFTER_PUBLISH_MAIN_SHA:-}" ]; then
                git --git-dir "$STUB_GH_AFTER_PUBLISH_GIT_DIR" update-ref refs/heads/main "$STUB_GH_AFTER_PUBLISH_MAIN_SHA"
            fi
            exit 0
            ;;
        *) echo "stub gh: unsupported release subcommand $sub" >&2; exit 1 ;;
    esac
fi

if [ "${1:-}" = "run" ]; then
    shift
    [ "${1:-}" = "download" ] || { echo "stub gh: unsupported run subcommand" >&2; exit 1; }
    shift
    run_id=""
    repo=""
    artifact=""
    dir=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --repo|-R) [ "$#" -ge 2 ] || exit 1; repo="$2"; shift 2 ;;
            --name|-n) [ "$#" -ge 2 ] || exit 1; artifact="$2"; shift 2 ;;
            --name=*|-n=*) artifact="${1#*=}"; shift ;;
            --dir|-D) [ "$#" -ge 2 ] || exit 1; dir="$2"; shift 2 ;;
            --dir=*|-D=*) dir="${1#*=}"; shift ;;
            -*) echo "stub gh: unsupported run download option $1" >&2; exit 1 ;;
            *)
                [ -z "$run_id" ] || { echo "stub gh: unexpected positional $1" >&2; exit 1; }
                run_id="$1"
                shift
                ;;
        esac
    done
    [ -n "$run_id" ] || { echo "stub gh: run download missing run id" >&2; exit 1; }
    [ -n "$repo" ] || { echo "stub gh: run download missing --repo" >&2; exit 1; }
    [ -n "$artifact" ] || { echo "stub gh: run download missing artifact name" >&2; exit 1; }
    [ -n "$dir" ] || { echo "stub gh: run download missing dir" >&2; exit 1; }
    if [ -n "$state_dir" ] && [ -f "$state_dir/fail-download-$artifact" ]; then
        echo "stub gh: simulated download failure" >&2
        exit 1
    fi
    case "$artifact" in
        *-fun-windows-amd64.exe) asset="fun-windows-amd64.exe" ;;
        *-fun-linux-amd64) asset="fun-linux-amd64" ;;
        *) echo "stub gh: unsupported artifact name $artifact" >&2; exit 1 ;;
    esac
    if [ -n "$state_dir" ] && [ -f "$state_dir/drop-download-$artifact" ]; then
        mkdir -p "$dir"
        exit 0
    fi
    [ -n "${STUB_GH_DOWNLOAD_DIR:-}" ] || { echo "stub gh: STUB_GH_DOWNLOAD_DIR not set" >&2; exit 1; }
    src="$STUB_GH_DOWNLOAD_DIR/$run_id/$asset"
    [ -f "$src" ] || { echo "stub gh: download fixture not found: $src" >&2; exit 1; }
    mkdir -p "$dir"
    cp "$src" "$dir/$asset"
    exit 0
fi

echo "stub gh: unsupported command" >&2
exit 1
STUB
chmod +x "$BIN_DIR/gh"
export PATH="$BIN_DIR:$PATH"

PASS_COUNT=0
pass() {
    echo "[PASS] $1"
    PASS_COUNT=$((PASS_COUNT + 1))
}
fail() {
    echo "[FAIL] $1" >&2
    exit 1
}
assert_eq() {
    [ "$1" = "$2" ] || fail "$3 (expected [$1], got [$2])"
}
assert_contains() {
    [[ "$1" == *"$2"* ]] || fail "$3 (missing [$2])"
}
assert_jq() {
    local json="$1" label="$2"
    shift 2
    printf '%s' "$json" | jq -e "$@" >/dev/null || fail "$label"
}

new_repo() {
    local name="$1"
    TEST_REPO="$TMP_ROOT/$name"
    TEST_REMOTE="$TEST_REPO-origin.git"
    rm -rf "$TEST_REPO" "$TEST_REMOTE" "$TEST_REPO-ghstate" "$TEST_REPO-prs" \
        "$TEST_REPO-downloads" "$TEST_REPO-runs" "$TEST_REPO-gh.log" "$TEST_REPO-artifacts.json" \
        "$TEST_REPO-repo-artifacts.json" "$TEST_REPO-event.json" "$TEST_REPO.out"
    unset STUB_GH_AFTER_PUBLISH_GIT_DIR STUB_GH_AFTER_PUBLISH_MAIN_SHA || true
    git init -q --bare "$TEST_REMOTE"
    git --git-dir "$TEST_REMOTE" symbolic-ref HEAD refs/heads/main
    git init -q -b main "$TEST_REPO"
    git -C "$TEST_REPO" config user.name "Test User"
    git -C "$TEST_REPO" config user.email "test@example.com"
    git -C "$TEST_REPO" config core.autocrlf false
    git -C "$TEST_REPO" remote add origin "$TEST_REMOTE"
    PR_DIR="$TEST_REPO-prs"
    mkdir -p "$PR_DIR"
    export STUB_GH_PR_DIR="$PR_DIR"
    GH_STATE_DIR="$TEST_REPO-ghstate"
    mkdir -p "$GH_STATE_DIR"
    export STUB_GH_STATE_DIR="$GH_STATE_DIR"
    GH_LOG="$TEST_REPO-gh.log"
    : > "$GH_LOG"
    export STUB_GH_LOG="$GH_LOG"
    DOWNLOAD_DIR="$TEST_REPO-downloads"
    mkdir -p "$DOWNLOAD_DIR"
    export STUB_GH_DOWNLOAD_DIR="$DOWNLOAD_DIR"
    RUNS_DIR="$TEST_REPO-runs"
    mkdir -p "$RUNS_DIR"
    export STUB_GH_RUNS_DIR="$RUNS_DIR"
    REPO_ARTIFACTS_FILE="$TEST_REPO-repo-artifacts.json"
    printf '%s' '{"total_count":0,"artifacts":[]}' > "$REPO_ARTIFACTS_FILE"
    export STUB_GH_REPO_ARTIFACTS_FILE="$REPO_ARTIFACTS_FILE"
    ARTIFACTS_FILE="$TEST_REPO-artifacts.json"
    clear_artifacts
    export STUB_GH_ARTIFACTS_FILE="$ARTIFACTS_FILE"
    EVENT_FILE="$TEST_REPO-event.json"
    echo '{}' > "$EVENT_FILE"
    OUT_FILE="$TEST_REPO.out"
    : > "$OUT_FILE"
}

write_fun_ini() {
    printf 'name = demo\nversion = %s\ndescription = demo project\n' "$2" > "$1/fun.ini"
}

commit_on_main() {
    local message="$1" filename="$2"
    printf '%s\n' "${3:-$message}" > "$TEST_REPO/$filename"
    git -C "$TEST_REPO" add "$filename"
    git -C "$TEST_REPO" commit -q -m "$message"
    git -C "$TEST_REPO" rev-parse HEAD
}

set_pr() {
    local sha="$1" branch="$2" number="$3" title="$4"
    jq -n --arg branch "$branch" --arg title "$title" --arg url "https://github.com/octo/repo/pull/$number" --argjson number "$number" \
        '[{number: $number, title: $title, html_url: $url, head: {ref: $branch}}]' > "$PR_DIR/$sha"
}

set_artifacts() {
    local names=("$@") json='{"total_count":0,"artifacts":[]}' name
    for name in "${names[@]}"; do
        json="$(printf '%s' "$json" | jq --arg name "$name" '.artifacts += [{name: $name}] | .total_count = (.artifacts | length)')"
    done
    printf '%s' "$json" > "$ARTIFACTS_FILE"
}

clear_artifacts() {
    printf '%s' '{"total_count":0,"artifacts":[]}' > "$ARTIFACTS_FILE"
}

make_local_artifacts() {
    local repo="$1" version="$2"
    local win_content="${3:-windows-binary-$version}"
    local linux_content="${4:-linux-binary-$version}"
    local root="$repo/artifacts"
    mkdir -p "$root/v${version}-fun-windows-amd64.exe" "$root/v${version}-fun-linux-amd64"
    printf '%s' "$win_content" > "$root/v${version}-fun-windows-amd64.exe/fun-windows-amd64.exe"
    printf '%s' "$linux_content" > "$root/v${version}-fun-linux-amd64/fun-linux-amd64"
}

clear_local_artifacts() {
    rm -rf "$1/artifacts"
}

release_state_file() {
    printf '%s/release-%s.json' "$GH_STATE_DIR" "$1"
}

release_assets_dir() {
    printf '%s/release-assets-%s' "$GH_STATE_DIR" "$1"
}

seed_release() {
    local tag="$1" draft="$2"
    shift 2
    local assets_json='[]' name
    for name in "$@"; do
        assets_json="$(printf '%s' "$assets_json" | jq --arg n "$name" '. + [{name: $n}]')"
    done
    jq -n --arg tag "$tag" --argjson draft "$draft" --argjson assets "$assets_json" \
        '{tag_name: $tag, name: $tag, draft: $draft, assets: $assets, notes: ""}' > "$(release_state_file "$tag")"
    rm -rf "$(release_assets_dir "$tag")"
    mkdir -p "$(release_assets_dir "$tag")"
}

seed_release_raw() {
    printf '%s' "$2" > "$(release_state_file "$1")"
}

set_lookup_error() {
    local tag="$1" mode="$2"
    rm -f "$GH_STATE_DIR/releases-list-error" "$GH_STATE_DIR/releases-list-raw"
    case "$mode" in
        network|401|403|429|500)
            printf '%s' "$mode" > "$GH_STATE_DIR/releases-list-error"
            ;;
        malformed)
            printf '%s' '{not valid json' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        zero-byte)
            : > "$GH_STATE_DIR/releases-list-raw"
            ;;
        non-array|unexpected)
            printf '%s' '{"message":"not an array"}' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        page-non-array)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":[]}],"bad-page"]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        entry-non-object)
            printf '%s' '[[1]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-tag)
            printf '%s' '[[{"tag_name":"","draft":true,"assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-tag-type)
            printf '%s' '[[{"tag_name":123,"draft":true,"assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-tag-missing)
            printf '%s' '[[{"draft":true,"assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-draft)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":"true","assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-draft-missing)
            printf '%s' '[[{"tag_name":"v0.1.0","assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-assets)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":"bad"}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-assets-missing)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-asset-entry)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":[{"name":123}]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-asset-name-missing)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":[{}]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-asset-non-object)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":["x"]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        invalid-other-entry)
            printf '%s' '[[{"tag_name":"v9.9.9","draft":true,"assets":[{"name":123}]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        duplicate)
            printf '%s' '[[{"tag_name":"v0.1.0","draft":true,"assets":[]},{"tag_name":"v0.1.0","draft":false,"assets":[]}]]' > "$GH_STATE_DIR/releases-list-raw"
            ;;
        *)
            echo "test: unknown lookup error mode $mode" >&2
            exit 1
            ;;
    esac
}

set_lookup_error_call() {
    printf '%s' "$2" > "$GH_STATE_DIR/releases-list-error-call-$1"
}

set_lookup_raw_call() {
    printf '%s' "$2" > "$GH_STATE_DIR/releases-list-raw-call-$1"
}

set_listing_pages() {
    printf '%s' "$1" > "$GH_STATE_DIR/releases-list-pages"
}

listing_call_count() {
    grep -Fxc 'api --paginate --slurp repos/octo/repo/releases?per_page=100' "$GH_LOG" || true
}

set_stub_fail() {
    : > "$GH_STATE_DIR/fail-$1-$2"
}

set_drop_upload() {
    printf '%s' "$2" > "$GH_STATE_DIR/drop-upload-$1"
}

set_repo_artifacts() {
    printf '%s' "$1" > "$REPO_ARTIFACTS_FILE"
}

set_repo_artifacts_raw() {
    printf '%s' "$1" > "$GH_STATE_DIR/repo-artifacts-raw"
}

set_repo_artifacts_pages() {
    printf '%s' "$1" > "$GH_STATE_DIR/repo-artifacts-pages"
}

set_download_artifact() {
    local run_id="$1" asset="$2" content="$3"
    mkdir -p "$DOWNLOAD_DIR/$run_id"
    printf '%s' "$content" > "$DOWNLOAD_DIR/$run_id/$asset"
}

set_run_fixture() {
    printf '%s' "$2" > "$RUNS_DIR/$1.json"
}

set_run_error() {
    printf '%s' "$2" > "$GH_STATE_DIR/run-error-$1"
}

set_verify_error() {
    printf '%s' "$2" > "$GH_STATE_DIR/releases-list-verify-error-$1"
}

set_drop_download() {
    printf '%s' "$2" > "$GH_STATE_DIR/drop-download-$1"
}

assert_release_draft() {
    local tag="$1" expected="$2" label="$3"
    [ -f "$(release_state_file "$tag")" ] || fail "$label: release $tag missing"
    assert_eq "$expected" "$(jq -r '.draft' "$(release_state_file "$tag")")" "$label"
}

assert_release_assets() {
    local tag="$1" label="$2"
    shift 2
    [ -f "$(release_state_file "$tag")" ] || fail "$label: release $tag missing"
    local expected_json
    expected_json="$(printf '%s\n' "$@" | jq -R . | jq -s 'sort')"
    assert_jq "$(cat "$(release_state_file "$tag")")" "$label" \
        --argjson expected "$expected_json" '([.assets[].name] | sort) == $expected'
}

assert_no_release() {
    local tag="$1" label="$2"
    [ ! -f "$(release_state_file "$tag")" ] || fail "$label: release $tag must not exist"
}

assert_stub_log_contains() {
    assert_contains "$(cat "$GH_LOG")" "$1" "$2"
}

assert_stub_log_not_contains() {
    [[ "$(cat "$GH_LOG")" != *"$1"* ]] || fail "$2 (unexpected [$1] in gh log)"
}

assert_checksum_file() {
    local file="$1" asset="$2" binary="$3" label="$4"
    [ -f "$file" ] || fail "$label: missing checksum file $file"
    assert_eq "1" "$(wc -l < "$file" | tr -d ' ')" "$label: checksum file must contain one line"
    assert_eq "10" "$(tail -c 1 "$file" | od -An -tuC | tr -d ' \n')" "$label: checksum file must end with newline"
    local expected actual
    expected="$(sha256sum "$binary" | awk -v a="$asset" '{print $1 "  " a}')"
    actual="$(cat "$file")"
    assert_eq "$expected" "$actual" "$label: checksum content"
    (cd "$(dirname "$file")" && sha256sum -c "$(basename "$file")" >/dev/null 2>&1) \
        || fail "$label: sha256sum -c must accept the checksum file"
}

set_event_before() {
    jq -n --arg before "$1" '{before: $before}' > "$EVENT_FILE"
}

run_plan() {
    local repo="$1" event_name="${2:-push}" sha="${3:-}"
    : > "$OUT_FILE"
    if [ -z "$sha" ]; then
        sha="$(git -C "$repo" rev-parse HEAD)"
    fi
    (
        cd "$repo"
        GITHUB_OUTPUT="$OUT_FILE" \
        GITHUB_EVENT_NAME="$event_name" \
        GITHUB_SHA="$sha" \
        GITHUB_REPOSITORY="octo/repo" \
        GITHUB_EVENT_PATH="$EVENT_FILE" \
        PATH="$BIN_DIR:$PATH" \
        bash "$SCRIPTS_DIR/release-plan.sh"
    )
}

plan_value() {
    sed -n "s/^$1=//p" "$OUT_FILE" | head -n 1
}

run_finalize() {
    local repo="$1" releases="$2" run_id="${3:-555}" artifacts_dir="${4:-$1/artifacts}"
    local rc=0
    (
        cd "$repo"
        RELEASES="$releases" \
        GITHUB_REPOSITORY="octo/repo" \
        GITHUB_RUN_ID="$run_id" \
        ARTIFACTS_DIR="$artifacts_dir" \
        PATH="$BIN_DIR:$PATH" \
        bash "$SCRIPTS_DIR/release-finalize.sh"
    ) || rc=$?
    if [ -n "${GH_LOG:-}" ] && [ -f "$GH_LOG" ] && grep -q 'releases/tags' "$GH_LOG"; then
        fail "finalize must not call the release-by-tag endpoint"
    fi
    return "$rc"
}

remote_ref() {
    git --git-dir "$1" rev-parse --verify "$2" 2>/dev/null || true
}

local_tag() {
    git -C "$1" rev-list -n 1 "refs/tags/$2" 2>/dev/null || true
}

create_version_commit() {
    local repo="$1" released="$2" version="$3" tmp blob tree commit
    tmp="$(mktemp)"
    git -C "$repo" show "${released}:fun.ini" > "$tmp"
    bash "$SCRIPTS_DIR/set-fun-ini-version.sh" "$tmp" "$version"
    blob="$(git -C "$repo" hash-object -w "$tmp")"
    rm -f "$tmp"
    tree="$(git -C "$repo" ls-tree "$released" | awk -v blob="$blob" '
        {
            split($0, parts, "\t")
            if (parts[2] == "fun.ini") {
                split(parts[1], fields, " ")
                print fields[1] " " fields[2] " " blob "\t" parts[2]
            } else {
                print $0
            }
        }' | git -C "$repo" mktree)"
    commit="$(GIT_AUTHOR_NAME="github-actions[bot]" \
        GIT_AUTHOR_EMAIL="41898282+github-actions[bot]@users.noreply.github.com" \
        GIT_COMMITTER_NAME="github-actions[bot]" \
        GIT_COMMITTER_EMAIL="41898282+github-actions[bot]@users.noreply.github.com" \
        git -C "$repo" commit-tree "$tree" -p "$released" -m "Release v$version [skip release]")"
    git -C "$repo" tag "v$version" "$commit"
    printf '%s' "$commit"
}

# ---------------------------------------------------------------------------
# set-fun-ini-version.sh byte preservation
# ---------------------------------------------------------------------------
printf 'name = fun\r\nversion = 0.1.0\r\nother = 1\r\n' > "$TMP_ROOT/ini-crlf"
bash "$SCRIPTS_DIR/set-fun-ini-version.sh" "$TMP_ROOT/ini-crlf" "1.2.3"
printf 'name = fun\r\nversion = 1.2.3\r\nother = 1\r\n' > "$TMP_ROOT/ini-crlf.expected"
cmp -s "$TMP_ROOT/ini-crlf" "$TMP_ROOT/ini-crlf.expected" || fail "set-fun-ini-version must preserve CRLF bytes"
present=$(tr -d '\r' < "$TMP_ROOT/ini-crlf")
assert_contains "$present" "version = 1.2.3" "set-fun-ini-version rewrites version"

printf 'name = fun\nversion = 0.1.0\n# trailing' > "$TMP_ROOT/ini-lf"
bash "$SCRIPTS_DIR/set-fun-ini-version.sh" "$TMP_ROOT/ini-lf" "2.0.0"
printf 'name = fun\nversion = 2.0.0\n# trailing' > "$TMP_ROOT/ini-lf.expected"
cmp -s "$TMP_ROOT/ini-lf" "$TMP_ROOT/ini-lf.expected" || fail "set-fun-ini-version must preserve LF and missing final newline"

printf 'name = fun\n' > "$TMP_ROOT/ini-missing"
if bash "$SCRIPTS_DIR/set-fun-ini-version.sh" "$TMP_ROOT/ini-missing" "1.0.0" >/dev/null 2>&1; then
    fail "set-fun-ini-version must fail when no version line exists"
fi
pass "set-fun-ini-version preserves bytes and rejects missing version line"

# ---------------------------------------------------------------------------
# plan: PR entries, no PR lookup
# ---------------------------------------------------------------------------
new_repo plan-pr
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
head="$(git -C "$TEST_REPO" rev-parse HEAD)"
run_plan "$TEST_REPO" pull_request "$head"
assert_eq "0" "$(plan_value count)" "PR count"
assert_eq "2" "$(plan_value build_count)" "PR build_count"
assert_eq "[]" "$(plan_value releases)" "PR releases"
assert_jq "$(plan_value matrix)" "PR matrix entries" --arg sha "$head" '(.include | length) == 2 and all(.include[]; .commit == $sha and .version == "" and .release == false)'
pass "PR plan emits two release:false entries for github.sha"

# ---------------------------------------------------------------------------
# plan: no-tag push range, PR metadata quoting, mixed bump sequence, skip marker
# ---------------------------------------------------------------------------
new_repo plan-mixed
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
a="$(commit_on_main "feat A" a.txt)"
b="$(commit_on_main "fix B" b.txt)"
c="$(commit_on_main "feat C" c.txt)"
d="$(commit_on_main "skip D [skip release]" d.txt)"
set_event_before "$base"
evil_branch='feature/branch "quoted" $(touch '"$TMP_ROOT"'/owned)'
evil_title='Feat "quoted" $(touch '"$TMP_ROOT"'/owned2) `id`'
set_pr "$a" "$evil_branch" 1 "$evil_title"
set_pr "$b" "fix/b" 2 "Fix B"
set_pr "$c" "feature/c" 3 "Feature C"
run_plan "$TEST_REPO"
assert_eq "3" "$(plan_value count)" "mixed plan count excludes skip commit"
assert_jq "$(plan_value releases)" "mixed plan releases" \
    --arg a "$a" --arg b "$b" --arg c "$c" --arg d "$d" --arg branch "$evil_branch" --arg title "$evil_title" '
    length == 3 and
    .[0].commit == $a and .[0].version == "0.1.0" and .[0].branch == $branch and .[0].pr_title == $title and
    .[1].commit == $b and .[1].version == "0.1.1" and .[1].branch == "fix/b" and
    .[2].commit == $c and .[2].version == "0.2.0" and
    (map(.commit) | index($d)) == null
'
[ ! -e "$TMP_ROOT/owned" ] && [ ! -e "$TMP_ROOT/owned2" ] || fail "PR metadata must not be shell-evaluated"
pass "no-tag range, mixed versions, PR metadata quoting and [skip release] skip"

new_repo plan-skip-only
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
commit_on_main "docs [skip release]" d.txt >/dev/null
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq '{"include":[]}' "$(plan_value matrix)" "skip-only matrix JSON"
assert_eq "0" "$(plan_value build_count)" "skip-only build_count"
assert_eq "0" "$(plan_value count)" "skip-only count"
pass "skip-only push emits valid empty matrix"

# ---------------------------------------------------------------------------
# plan: refined skip-marker matching (issue #25, task 2.10)
# ---------------------------------------------------------------------------
new_repo plan-skip-marker-prose
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
p1="$(commit_on_main "$(printf 'Document the skip marker\n\nDescribe skipping with `[skip release]` and recovery.')" p1.txt)"
p2="$(commit_on_main "$(printf 'Mention the marker inline\n\nThis body line mentions [skip release] together with other prose text.')" p2.txt)"
p3="$(commit_on_main "Normal follow-up" p3.txt)"
set_pr "$p1" "doc/skip-documentation" 38 "Document how to skip a release"
set_pr "$p2" "doc/inline-mention" 39 "Mention skip marker inline"
set_pr "$p3" "fix/after-docs" 40 "Fix after docs"
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq "3" "$(plan_value count)" "prose/backtick body mention must not skip"
assert_eq "6" "$(plan_value build_count)" "prose plan build_count"
assert_jq "$(plan_value releases)" "prose body mention planned with next versions" \
    --arg p1 "$p1" --arg p2 "$p2" --arg p3 "$p3" '
    length == 3 and
    .[0].commit == $p1 and .[0].version == "0.0.1" and
    .[1].commit == $p2 and .[1].version == "0.0.2" and
    .[2].commit == $p3 and .[2].version == "0.0.3"
'
pass "body prose/backtick/inline [skip release] mentions do not skip"

new_repo plan-skip-marker-subject
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
s1="$(commit_on_main "Feature [skip release] title" s1.txt)"
s2="$(commit_on_main "After skipped subject" s2.txt)"
set_pr "$s1" "feature/marker" 41 "Feature [skip release] title"
set_pr "$s2" "feature/after" 42 "After skipped subject"
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "subject marker skips"
assert_jq "$(plan_value releases)" "subject marker does not consume a version" \
    --arg s2 "$s2" '
    length == 1 and .[0].commit == $s2 and .[0].version == "0.1.0"
'
pass "subject-line marker (PR title) skips without consuming a version"

new_repo plan-skip-marker-standalone
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
st1="$(commit_on_main "$(printf 'Chore cleanup\n\nSome context line.\n   \t[skip release]  \nAnother body line.')" st1.txt)"
printf 'Chore no trailing newline\n\n\t [skip release]  ' > "$TMP_ROOT/plan-skip-marker-standalone-msg"
printf 'st2\n' > "$TEST_REPO/st2.txt"
git -C "$TEST_REPO" add st2.txt
git -C "$TEST_REPO" commit -q --cleanup=verbatim -F "$TMP_ROOT/plan-skip-marker-standalone-msg"
st2="$(git -C "$TEST_REPO" rev-parse HEAD)"
st3="$(commit_on_main "After standalone markers" st3.txt)"
set_pr "$st3" "fix/after-standalone" 43 "After standalone markers"
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "standalone marker lines skip"
assert_jq "$(plan_value releases)" "standalone markers do not consume versions" \
    --arg st3 "$st3" --arg st1 "$st1" --arg st2 "$st2" '
    length == 1 and .[0].commit == $st3 and .[0].version == "0.0.1" and
    (map(.commit) | index($st1)) == null and (map(.commit) | index($st2)) == null
'
pass "standalone [skip release] line with surrounding whitespace skips (trailing newline or not)"

new_repo plan-skip-marker-version-and-empty
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" commit -q --allow-empty --allow-empty-message -m ""
empty_msg="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" commit -q --allow-empty -m "Release v0.1.0 [skip release]"
after="$(commit_on_main "After version commit" after.txt)"
set_pr "$empty_msg" "fix/empty-message" 44 "Fix with empty message"
set_pr "$after" "fix/after-version" 45 "After version commit"
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq "2" "$(plan_value count)" "version commit skipped while empty message planned"
assert_jq "$(plan_value releases)" "version commit skipped and empty message planned" \
    --arg empty "$empty_msg" --arg after "$after" '
    length == 2 and
    .[0].commit == $empty and .[0].version == "0.0.1" and
    .[1].commit == $after and .[1].version == "0.0.2"
'
pass "Release vX.Y.Z [skip release] version commit skips and empty messages are handled"

# ---------------------------------------------------------------------------
# plan: out-of-range tag components ignored (QA-R1-02)
# ---------------------------------------------------------------------------
new_repo plan-overflow-tag
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
oa="$(commit_on_main "A" a.txt)"
ob="$(commit_on_main "B" b.txt)"
oc="$(commit_on_main "C" c.txt)"
git -C "$TEST_REPO" tag "v18446744073709551616.0.0" "$oa"
git -C "$TEST_REPO" tag "v1.2" "$oa"
set_event_before "$ob"
set_pr "$oc" "feature/c" 3 "Feature C"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "out-of-range tag ignored so push range boundary is used"
assert_jq "$(plan_value releases)" "overflow tag ignored" --arg oc "$oc" \
    'length == 1 and .[0].commit == $oc and .[0].version == "0.1.0"'
pass "out-of-range tag components are treated as malformed and ignored"

# ---------------------------------------------------------------------------
# plan: multi-commit merged branch lands as one mainline release (SEC-R2-01)
# ---------------------------------------------------------------------------
new_repo plan-merge-commit
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" checkout -q -b feature/multi
c1="$(commit_on_main "branch c1" c1.txt)"
c2="$(commit_on_main "branch c2" c2.txt)"
c3="$(commit_on_main "branch c3" c3.txt)"
git -C "$TEST_REPO" checkout -q main
git -C "$TEST_REPO" merge -q --no-ff -m "Merge feature/multi (#9)" feature/multi
merge_sha="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_event_before "$base"
set_pr "$merge_sha" "feature/multi" 9 "Multi PR"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "merge commit PR lands as one release"
assert_eq "2" "$(plan_value build_count)" "merge commit PR has two build entries"
assert_jq "$(plan_value releases)" "merged branch branch commits not released" \
    --arg merge "$merge_sha" --arg c1 "$c1" --arg c2 "$c2" --arg c3 "$c3" '
    length == 1 and .[0].commit == $merge and .[0].version == "0.1.0" and .[0].branch == "feature/multi" and
    (map(.commit) | index($c1)) == null and (map(.commit) | index($c2)) == null and (map(.commit) | index($c3)) == null
'
pass "merged PR branch commits are not planned as separate releases (first-parent only)"

# ---------------------------------------------------------------------------
# plan: tagged-boundary first-parent merge path (existing tag -> merge release)
# ---------------------------------------------------------------------------
new_repo plan-merge-after-tag
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" tag v1.0.0 "$base"
git -C "$TEST_REPO" checkout -q -b feature/after
t1="$(commit_on_main "tagged branch c1" t1.txt)"
t2="$(commit_on_main "tagged branch c2" t2.txt)"
t3="$(commit_on_main "tagged branch c3" t3.txt)"
git -C "$TEST_REPO" checkout -q main
git -C "$TEST_REPO" merge -q --no-ff -m "Merge feature/after (#10)" feature/after
merge_sha="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_event_before "$base"
set_pr "$merge_sha" "feature/after" 10 "After Tag PR"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "tagged-boundary merge lands as one release"
assert_eq "2" "$(plan_value build_count)" "tagged-boundary merge has two build entries"
assert_jq "$(plan_value releases)" "tagged-boundary merge branch commits not released" \
    --arg merge "$merge_sha" --arg t1 "$t1" --arg t2 "$t2" --arg t3 "$t3" '
    length == 1 and .[0].commit == $merge and .[0].version == "1.1.0" and .[0].branch == "feature/after" and
    (map(.commit) | index($t1)) == null and (map(.commit) | index($t2)) == null and (map(.commit) | index($t3)) == null
'
pass "tagged-boundary path uses first-parent commits and releases only the merge commit"

# ---------------------------------------------------------------------------
# plan: exact 128-release / 256-job boundary is allowed
# ---------------------------------------------------------------------------
new_repo plan-matrix-boundary-128
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
for i in $(seq 1 128); do
    git -C "$TEST_REPO" commit -q --allow-empty -m "b$i"
done
set_event_before "$base"
run_plan "$TEST_REPO"
assert_eq "128" "$(plan_value count)" "128 releases plan count"
assert_eq "256" "$(plan_value build_count)" "128 releases build_count is 256"
assert_jq "$(plan_value matrix)" "128 releases matrix has 256 entries" \
    '(.include | length) == 256 and .include[0].version == "0.0.1" and .include[255].version == "0.0.128"'
assert_jq "$(plan_value releases)" "128 releases array length and version" \
    'length == 128 and .[127].version == "0.0.128"'
pass "exact 128-release / 256-job matrix boundary is allowed"

# ---------------------------------------------------------------------------
# plan: fail closed when the build matrix would exceed GitHub's 256-job cap
# ---------------------------------------------------------------------------
new_repo plan-matrix-cap
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
for i in $(seq 1 129); do
    git -C "$TEST_REPO" commit -q --allow-empty -m "c$i"
done
set_event_before "$base"
if run_plan "$TEST_REPO" > "$TMP_ROOT/plan-matrix-cap.log" 2>&1; then
    fail "plan must fail closed when matrix exceeds 256 jobs"
fi
assert_contains "$(cat "$TMP_ROOT/plan-matrix-cap.log")" "256-job limit" "matrix cap error"
assert_eq "0" "$(grep -c '^count=' "$OUT_FILE" || true)" "failed cap plan emits no outputs"
pass "plan fails closed when planned matrix would exceed GitHub's 256-job limit"

# ---------------------------------------------------------------------------
# plan: genuine dangling-tag retry vs arbitrary fake tag (REVIEW-R1-01)
# ---------------------------------------------------------------------------
new_repo plan-retry
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "genuine dangling retry count"
assert_eq "0" "$(plan_value build_count)" "genuine dangling retry build_count"
assert_eq '{"include":[]}' "$(plan_value matrix)" "genuine dangling retry matrix"
assert_jq "$(plan_value releases)" "genuine retry entry" --arg vc "$vc" --arg a "$a" \
    'length == 1 and (.[0] | .retry == true and .commit == $a and .version == "0.1.0" and .tag_commit == $vc and .branch == "feature/x")'
pass "plan emits retry entry for genuine dangling version commit"

new_repo plan-fake-tag
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
git -C "$TEST_REPO" checkout -q -b feature/evil
printf 'evil\n' > "$TEST_REPO/evil.txt"
git -C "$TEST_REPO" add evil.txt
git -C "$TEST_REPO" commit -q -m "unreviewed feature work"
x="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" tag v1.0.0 "$x"
git -C "$TEST_REPO" push -q origin v1.0.0
git -C "$TEST_REPO" checkout -q main
run_plan "$TEST_REPO"
assert_eq "0" "$(plan_value count)" "arbitrary tagged commit must not be planned for retry"
assert_eq "0" "$(plan_value build_count)" "arbitrary tag no build entries"
assert_eq "[]" "$(plan_value releases)" "arbitrary tag releases empty"
pass "arbitrary tagged commit is never planned for retry"

# ---------------------------------------------------------------------------
# plan: remote main query failure must fail (REVIEW-R1-03)
# ---------------------------------------------------------------------------
new_repo plan-dead-origin
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
git -C "$TEST_REPO" remote set-url origin "$TMP_ROOT/does-not-exist.git"
if run_plan "$TEST_REPO" > "$TMP_ROOT/plan-dead.log" 2>&1; then
    fail "plan must fail when remote main tip cannot be queried"
fi
assert_contains "$(cat "$TMP_ROOT/plan-dead.log")" "remote main tip" "plan dead origin error"
pass "plan fails clearly when git ls-remote fails"

# ---------------------------------------------------------------------------
# finalize: fresh release, tag/tree/main update, idempotent matching-tag reuse
# ---------------------------------------------------------------------------
new_repo fin-basic
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0 "windows-v0.1.0" "linux-v0.1.0"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-basic.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "fresh finalize did not create tag"
assert_eq "Release v0.1.0 [skip release]" "$(git -C "$TEST_REPO" log -1 --format=%s "$v")" "version commit subject"
assert_eq "$a" "$(git -C "$TEST_REPO" log -1 --format=%P "$v")" "version commit parent"
assert_eq "fun.ini" "$(git -C "$TEST_REPO" diff-tree --no-commit-id --name-only -r "$v")" "version commit touches only fun.ini"
assert_contains "$(git -C "$TEST_REPO" show "$v:fun.ini")" "version = 0.1.0" "tagged fun.ini version"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "remote main advanced"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "tag pushed"
assert_release_draft v0.1.0 false "fresh release published"
assert_release_assets v0.1.0 "fresh release has exactly four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_checksum_file "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe.sha256" \
    fun-windows-amd64.exe "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe" "Windows checksum"
assert_checksum_file "$(release_assets_dir v0.1.0)/fun-linux-amd64.sha256" \
    fun-linux-amd64 "$(release_assets_dir v0.1.0)/fun-linux-amd64" "Linux checksum"
assert_eq "windows-v0.1.0" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "uploaded Windows binary content"
assert_eq "linux-v0.1.0" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "uploaded Linux binary content"
notes="$(jq -r '.notes' "$(release_state_file v0.1.0)")"
assert_contains "$notes" "Feature A" "non-major notes contain PR title"
assert_contains "$notes" "#1" "non-major notes contain PR number"
assert_contains "$notes" "https://github.com/octo/repo/pull/1" "non-major notes contain PR link"
[[ "$notes" != *"Breaking changes"* ]] || fail "non-major notes must not contain Breaking changes"
assert_stub_log_contains "release create v0.1.0 --repo octo/repo --draft --verify-tag --title v0.1.0 --notes-file " "fresh release create required flags"
assert_stub_log_contains "release upload v0.1.0 " "fresh release upload command"
assert_stub_log_contains "--repo octo/repo --clobber" "fresh release upload repo and clobber flags"
assert_stub_log_contains "release edit v0.1.0 --repo octo/repo --draft=false" "fresh release publish edit flags"
assert_stub_log_not_contains "releases/tags" "fresh release must not call release-by-tag endpoint"
assert_eq "2" "$(listing_call_count)" "fresh release performs initial and fresh post-upload listing lookups"
# Matching existing tag reuse with artifacts absent retries main; published release no-ops.
clear_local_artifacts "$TEST_REPO"
git --git-dir "$TEST_REMOTE" update-ref refs/heads/main "$a"
clear_artifacts
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-basic-reuse.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "matching tag reuse retries main"
assert_eq "$v" "$(local_tag "$TEST_REPO" v0.1.0)" "matching tag unchanged"
assert_release_draft v0.1.0 false "existing published release stays published"
assert_release_assets v0.1.0 "existing published release assets unchanged" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "$notes" "$(jq -r '.notes' "$(release_state_file v0.1.0)")" "existing published release notes unchanged"
assert_stub_log_not_contains "release create v0.1.0" "published no-op must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "published no-op must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "published no-op must not edit the release"
assert_stub_log_contains "api --paginate --slurp repos/octo/repo/releases?per_page=100" "published no-op uses paginated releases listing lookup"
assert_stub_log_not_contains "releases/tags" "published no-op must not call release-by-tag endpoint"
assert_eq "1" "$(listing_call_count)" "published no-op performs exactly one listing lookup"
pass "finalize publishes fresh release with checksums/notes, updates main and reuses matching/published release without artifacts"

# ---------------------------------------------------------------------------
# finalize: fake existing version-looking tag must fail (REVIEW-R1-02)
# ---------------------------------------------------------------------------
new_repo fin-fake-tag
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
printf 'extra\n' > "$TEST_REPO/extra.txt"
git -C "$TEST_REPO" add extra.txt
git -C "$TEST_REPO" commit -q -m "Release v0.1.0 [skip release]"
fake="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" tag v0.1.0 "$fake"
git -C "$TEST_REPO" push -q origin v0.1.0
git -C "$TEST_REPO" reset -q --hard "$a"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-fake-tag.log" 2>&1; then
    fail "fake version commit with extra file must fail existing-tag reuse"
fi
assert_eq "$fake" "$(local_tag "$TEST_REPO" v0.1.0)" "fake tag not moved locally"
assert_eq "$fake" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "fake tag not moved remotely"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main not advanced to fake commit"
pass "fake existing version-looking tag is rejected as mismatched without overwrite/push"

new_repo fin-fake-tag-nochange
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
git -C "$TEST_REPO" commit -q --allow-empty -m "Release v0.1.0 [skip release]"
fake="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" tag v0.1.0 "$fake"
git -C "$TEST_REPO" push -q origin v0.1.0
git -C "$TEST_REPO" reset -q --hard "$a"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-fake-tag-nochange.log" 2>&1; then
    fail "fake version commit with unchanged fun.ini must fail existing-tag reuse"
fi
assert_eq "$fake" "$(local_tag "$TEST_REPO" v0.1.0)" "unchanged fake tag not moved"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main not advanced to unchanged fake commit"
pass "fake existing tag with unchanged fun.ini is rejected as mismatched"

# Genuine empty-diff version commit (fun.ini already has the planned version):
# first finalize, idempotent rerun, main retry, dangling retry and next release.
new_repo fin-empty-diff
write_fun_ini "$TEST_REPO" 0.1.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
assert_jq "$releases" "empty-diff plan version 0.1.0" --arg a "$a" 'length == 1 and .[0].version == "0.1.0" and .[0].commit == $a'
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-empty-diff.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "empty-diff finalize did not create tag"
assert_eq "$a" "$(git -C "$TEST_REPO" log -1 --format=%P "$v")" "empty-diff version commit parent"
assert_eq "Release v0.1.0 [skip release]" "$(git -C "$TEST_REPO" log -1 --format=%s "$v")" "empty-diff version commit subject"
assert_eq "" "$(git -C "$TEST_REPO" diff-tree --no-commit-id --name-only -r "$v")" "empty-diff version commit has empty diff"
assert_eq "$(git -C "$TEST_REPO" rev-parse "${a}^{tree}")" "$(git -C "$TEST_REPO" rev-parse "${v}^{tree}")" "empty-diff tag tree equals released tree"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "empty-diff first finalize advances main"
assert_release_draft v0.1.0 false "empty-diff release published"
before_count="$(git -C "$TEST_REPO" rev-list --all --count)"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-empty-diff-rerun.log" 2>&1
assert_eq "$v" "$(local_tag "$TEST_REPO" v0.1.0)" "empty-diff rerun reuses tag"
assert_eq "$before_count" "$(git -C "$TEST_REPO" rev-list --all --count)" "empty-diff rerun creates no duplicate commit"
git --git-dir "$TEST_REMOTE" update-ref refs/heads/main "$a"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-empty-diff-retry-main.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "empty-diff matching tag retries main without artifacts"
# Dangling retry/coverage path: remote main reset to released commit, tag remains dangling.
git --git-dir "$TEST_REMOTE" update-ref refs/heads/main "$a"
run_plan "$TEST_REPO"
assert_eq "1" "$(plan_value count)" "empty-diff dangling tag retry count"
assert_eq "0" "$(plan_value build_count)" "empty-diff dangling tag retry build_count"
assert_eq '{"include":[]}' "$(plan_value matrix)" "empty-diff dangling tag retry matrix"
assert_jq "$(plan_value releases)" "empty-diff dangling retry entry" --arg a "$a" --arg v "$v" \
    'length == 1 and (.[0] | .retry == true and .commit == $a and .version == "0.1.0" and .tag_commit == $v)'
clear_artifacts
run_finalize "$TEST_REPO" "$(plan_value releases)" > "$TMP_ROOT/fin-empty-diff-retry.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "empty-diff retry-only finalize advances main"
# Next mainline commit after the empty-diff tag is planned as the next version.
git -C "$TEST_REPO" fetch -q origin main
git -C "$TEST_REPO" reset -q --hard origin/main
b="$(commit_on_main "fix: B" b.txt)"
git -C "$TEST_REPO" push -q origin main
set_pr "$b" "fix/b" 2 "Fix B"
run_plan "$TEST_REPO"
assert_jq "$(plan_value releases)" "next release after empty-diff tag" --arg b "$b" \
    'length == 1 and .[0].commit == $b and .[0].version == "0.1.1"'
pass "empty-diff version commit accepted for finalize, rerun, dangling retry and next release"

# ---------------------------------------------------------------------------
# release-version-commit.sh direct validation
# ---------------------------------------------------------------------------
run_version_helper() {
    (
        cd "$TEST_REPO"
        bash "$SCRIPTS_DIR/release-version-commit.sh" "$1" "$2" "$3"
    )
}

new_repo version-helper
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
genuine="$(create_version_commit "$TEST_REPO" "$base" "0.1.0")"
git -C "$TEST_REPO" tag -d v0.1.0 >/dev/null
run_version_helper "$base" "0.1.0" "$genuine" || fail "release-version-commit.sh must accept genuine version commit"

other="$(commit_on_main "other" other.txt)"
if run_version_helper "$other" "0.1.0" "$genuine"; then
    fail "release-version-commit.sh must reject wrong parent"
fi

wrong_subject="$(git -C "$TEST_REPO" -c user.name=T -c user.email=t@e \
    commit-tree "$(git -C "$TEST_REPO" rev-parse "${genuine}^{tree}")" -p "$base" -m "not a release commit")"
if run_version_helper "$base" "0.1.0" "$wrong_subject"; then
    fail "release-version-commit.sh must reject wrong subject"
fi

fake_unchanged="$(git -C "$TEST_REPO" -c user.name=T -c user.email=t@e \
    commit-tree "$(git -C "$TEST_REPO" rev-parse "${base}^{tree}")" -p "$base" -m "Release v0.1.0 [skip release]")"
if run_version_helper "$base" "0.1.0" "$fake_unchanged"; then
    fail "release-version-commit.sh must reject unchanged wrong fun.ini"
fi

ini_tmp="$(mktemp)"
git -C "$TEST_REPO" show "${base}:fun.ini" > "$ini_tmp"
bash "$SCRIPTS_DIR/set-fun-ini-version.sh" "$ini_tmp" "0.1.0"
expected_blob="$(git -C "$TEST_REPO" hash-object -w "$ini_tmp")"
rm -f "$ini_tmp"

mode_tree="$(git -C "$TEST_REPO" ls-tree "$base" | awk -v blob="$expected_blob" '
    {
        split($0, parts, "\t")
        if (parts[2] == "fun.ini") {
            split(parts[1], fields, " ")
            print "100755 " fields[2] " " blob "\t" parts[2]
        } else {
            print $0
        }
    }' | git -C "$TEST_REPO" mktree)"
mode_commit="$(git -C "$TEST_REPO" -c user.name=T -c user.email=t@e \
    commit-tree "$mode_tree" -p "$base" -m "Release v0.1.0 [skip release]")"
if run_version_helper "$base" "0.1.0" "$mode_commit"; then
    fail "release-version-commit.sh must reject fun.ini mode change"
fi

sub_tree="$(printf '100644 blob %s\tsub.txt\n' "$expected_blob" | git -C "$TEST_REPO" mktree)"
type_tree="$(git -C "$TEST_REPO" ls-tree "$base" | awk -v tree="$sub_tree" '
    {
        split($0, parts, "\t")
        if (parts[2] == "fun.ini") {
            print "040000 tree " tree "\t" parts[2]
        } else {
            print $0
        }
    }' | git -C "$TEST_REPO" mktree)"
type_commit="$(git -C "$TEST_REPO" -c user.name=T -c user.email=t@e \
    commit-tree "$type_tree" -p "$base" -m "Release v0.1.0 [skip release]")"
if run_version_helper "$base" "0.1.0" "$type_commit"; then
    fail "release-version-commit.sh must reject fun.ini type change"
fi

extra_blob="$(printf 'extra\n' | git -C "$TEST_REPO" hash-object -w --stdin)"
extra_tree="$( { git -C "$TEST_REPO" ls-tree "$genuine"; printf '100644 blob %s\textra.txt\n' "$extra_blob"; } | LC_ALL=C sort | git -C "$TEST_REPO" mktree)"
extra_commit="$(git -C "$TEST_REPO" -c user.name=T -c user.email=t@e \
    commit-tree "$extra_tree" -p "$base" -m "Release v0.1.0 [skip release]")"
if run_version_helper "$base" "0.1.0" "$extra_commit"; then
    fail "release-version-commit.sh must reject non-fun.ini file modification"
fi
pass "release-version-commit.sh rejects wrong parent/subject/type/mode/extra files"

new_repo version-helper-empty
write_fun_ini "$TEST_REPO" 0.1.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "already at version"
base="$(git -C "$TEST_REPO" rev-parse HEAD)"
empty_diff="$(create_version_commit "$TEST_REPO" "$base" "0.1.0")"
git -C "$TEST_REPO" tag -d v0.1.0 >/dev/null
assert_eq "$(git -C "$TEST_REPO" rev-parse "${base}^{tree}")" "$(git -C "$TEST_REPO" rev-parse "${empty_diff}^{tree}")" \
    "empty-diff version commit tree equals released tree"
run_version_helper "$base" "0.1.0" "$empty_diff" || fail "release-version-commit.sh must accept genuine empty-diff version commit"
pass "release-version-commit.sh accepts the genuine empty-diff version commit"

# ---------------------------------------------------------------------------
# finalize: malformed empty artifact names must fail (QA-R1-03)
# ---------------------------------------------------------------------------
new_repo fin-empty-artifacts
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
malformed="$(plan_value releases | jq -c '[.[0] | .artifacts = {windows: "", linux: ""}]')"
clear_artifacts
if run_finalize "$TEST_REPO" "$malformed" > "$TMP_ROOT/fin-empty-artifacts.log" 2>&1; then
    fail "empty artifact names must fail finalize even with zero run artifacts"
fi
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.0)" "no tag for malformed artifact entry"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main unchanged for malformed artifact entry"
assert_contains "$(cat "$TMP_ROOT/fin-empty-artifacts.log")" "malformed release entries" "malformed artifact error"
pass "empty artifact names are rejected and cannot match zero run artifacts"

# ---------------------------------------------------------------------------
# finalize: strict raw JSON schema + full hex SHA validation (QA-R2-02/03)
# ---------------------------------------------------------------------------
new_repo fin-malformed
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
base_entry="$(plan_value releases | jq -c '.[0]')"
short_a="${a:0:8}"
opt_path="$TMP_ROOT/qa-opt-out"
malformed_labels=(
    "commit HEAD"
    "commit short SHA"
    "commit option-like"
    "version trailing newline"
    "tag trailing newline"
    "tag version mismatch"
    "retry non-boolean"
    "retry missing tag_commit"
    "retry HEAD tag_commit"
    "retry option-like tag_commit"
)
malformed_entries=(
    "$(jq -cn --argjson e "$base_entry" '$e | .commit = "HEAD"')"
    "$(jq -cn --argjson e "$base_entry" --arg short "$short_a" '$e | .commit = $short')"
    "$(jq -cn --argjson e "$base_entry" --arg opt "$opt_path" '$e | .commit = $opt')"
    "$(printf '%s' "$base_entry" | jq -c '.version = "0.1.0\n" | .tag = "v0.1.0\n"')"
    "$(printf '%s' "$base_entry" | jq -c '.tag = "v0.1.0\n"')"
    "$(printf '%s' "$base_entry" | jq -c '.tag = "v0.1.1"')"
    "$(printf '%s' "$base_entry" | jq -c '.retry = "false"')"
    "$(printf '%s' "$base_entry" | jq -c '.retry = true')"
    "$(printf '%s' "$base_entry" | jq -c '.retry = true | .tag_commit = "HEAD"')"
    "$(printf '%s' "$base_entry" | jq -c --arg opt "$opt_path" '.retry = true | .tag_commit = $opt')"
)
for idx in "${!malformed_labels[@]}"; do
    json="$(jq -cn --argjson e "${malformed_entries[$idx]}" '[$e]')"
    if run_finalize "$TEST_REPO" "$json" > "$TMP_ROOT/fin-malformed.log" 2>&1; then
        fail "malformed plan entry accepted (${malformed_labels[$idx]})"
    fi
    assert_eq "" "$(local_tag "$TEST_REPO" v0.1.0)" "no tag created for ${malformed_labels[$idx]}"
    assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main unchanged for ${malformed_labels[$idx]}"
    [ ! -e "$opt_path" ] && [ ! -e "${opt_path}:fun.ini" ] || fail "option-like plan value created side file"
done
[ ! -e "$opt_path" ] && [ ! -e "${opt_path}:fun.ini" ] || fail "option-like plan value created side file"
pass "malformed plan schema/SHA entries rejected before git commands without mutation"

# ---------------------------------------------------------------------------
# finalize: missing artifact fails, rerun with run-scoped artifacts completes
# ---------------------------------------------------------------------------
new_repo fin-missing-artifact
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-missing.log" 2>&1; then
    fail "missing platform artifact must fail finalize"
fi
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.0)" "no tag when artifact missing"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main unchanged when artifact missing"
assert_no_release v0.1.0 "missing run artifact must not publish"
assert_contains "$(cat "$TMP_ROOT/fin-missing.log")" "Unreleased commits" "missing run artifact recorded unreleased"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-missing-rerun.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "rerun with both artifacts must create tag"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "rerun advances main"
assert_release_draft v0.1.0 false "rerun publishes release"
pass "missing artifact blocks release and rerun completes with run-scoped artifacts"

# ---------------------------------------------------------------------------
# finalize: retry-only genuine entry pushes main without artifacts; fake/missing tag rejected
# ---------------------------------------------------------------------------
new_repo fin-retry
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
clear_artifacts
seed_release v0.1.0 false
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry.log" 2>&1
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry-only finalize advances main without artifacts"
assert_release_draft v0.1.0 false "retry published release remains published"
assert_stub_log_not_contains "release create v0.1.0" "retry published no-op must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "retry published no-op must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "retry published no-op must not edit the release"
pass "retry-only published release no-ops without artifacts and pushes genuine existing version commit"

new_repo fin-retry-fake
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
git -C "$TEST_REPO" checkout -q -b feature/evil
printf 'evil\n' > "$TEST_REPO/evil.txt"
git -C "$TEST_REPO" add evil.txt
git -C "$TEST_REPO" commit -q -m "unreviewed feature work"
x="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" tag v1.0.0 "$x"
git -C "$TEST_REPO" push -q origin v1.0.0
git -C "$TEST_REPO" checkout -q main
fake_retry="$(jq -cn --arg a "$a" --arg x "$x" '
    [{retry: true, commit: $a, version: "1.0.0", tag: "v1.0.0", branch: "", pr_number: null,
      pr_title: null, pr_url: null,
      artifacts: {windows: "v1.0.0-fun-windows-amd64.exe", linux: "v1.0.0-fun-linux-amd64"},
      tag_commit: $x}]')"
if run_finalize "$TEST_REPO" "$fake_retry" > "$TMP_ROOT/fin-retry-fake.log" 2>&1; then
    fail "retry finalize must reject an arbitrary tagged commit"
fi
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "fake retry must not advance main"
assert_eq "$x" "$(local_tag "$TEST_REPO" v1.0.0)" "fake retry tag preserved"
pass "finalize rejects fake retry tag without pushing main"

new_repo fin-retry-missing-tag
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" tag -d v0.1.0 >/dev/null
missing_tag_retry="$(jq -cn --arg a "$a" --arg vc "$vc" '
    [{retry: true, commit: $a, version: "0.1.0", tag: "v0.1.0", branch: "", pr_number: null,
      pr_title: null, pr_url: null,
      artifacts: {windows: "v0.1.0-fun-windows-amd64.exe", linux: "v0.1.0-fun-linux-amd64"},
      tag_commit: $vc}]')"
if run_finalize "$TEST_REPO" "$missing_tag_retry" > "$TMP_ROOT/fin-retry-missing-tag.log" 2>&1; then
    fail "retry finalize must fail when the tag ref is missing"
fi
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "missing retry tag must not advance main"
assert_contains "$(cat "$TMP_ROOT/fin-retry-missing-tag.log")" "Unreleased commits" "missing retry tag reported unreleased"
pass "finalize fails explicitly when retry tag ref does not resolve to tag_commit"

# ---------------------------------------------------------------------------
# finalize: broken middle commit and stale-plan coverage guard
# ---------------------------------------------------------------------------
new_repo fin-broken
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
o="$(git -C "$TEST_REPO" rev-parse HEAD)"
a="$(commit_on_main "feat: A" a.txt)"
b="$(commit_on_main "fix: B" b.txt)"
c="$(commit_on_main "feat: C" c.txt)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_pr "$b" "fix/b" 2 "Fix B"
set_pr "$c" "feature/c" 3 "Feature C"
set_event_before "$o"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64" "v0.2.0-fun-windows-amd64.exe" "v0.2.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
make_local_artifacts "$TEST_REPO" 0.2.0
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-broken.log" 2>&1; then
    fail "broken middle commit must fail finalize"
fi
va="$(local_tag "$TEST_REPO" v0.1.0)"
vc="$(local_tag "$TEST_REPO" v0.2.0)"
[ -n "$va" ] && [ -n "$vc" ] || fail "A and C must be tagged"
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.1)" "B must not be tagged"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main ends at C version commit"
assert_contains "$(cat "$TMP_ROOT/fin-broken.log")" "$b" "broken commit named unreleased"
assert_release_draft v0.1.0 false "A release published"
assert_release_draft v0.2.0 false "C release published"
assert_no_release v0.1.1 "B release not created"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-broken-stale.log" 2>&1
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.1)" "stale rerun leaves B untagged"
assert_eq "$va" "$(local_tag "$TEST_REPO" v0.1.0)" "stale rerun preserves A tag"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.2.0)" "stale rerun preserves C tag"
assert_stub_log_not_contains "release create v0.1.1" "stale rerun must not create B release"
pass "broken middle commit releases later commits; stale rerun skips covered commit"

# ---------------------------------------------------------------------------
# finalize: multi-release only newest version commit reaches main
# ---------------------------------------------------------------------------
new_repo fin-multi
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
o="$(git -C "$TEST_REPO" rev-parse HEAD)"
a="$(commit_on_main "feat: A" a.txt)"
b="$(commit_on_main "fix: B" b.txt)"
c="$(commit_on_main "feat: C" c.txt)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_pr "$b" "fix/b" 2 "Fix B"
set_pr "$c" "feature/c" 3 "Feature C"
set_event_before "$o"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts \
    "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64" \
    "v0.1.1-fun-windows-amd64.exe" "v0.1.1-fun-linux-amd64" \
    "v0.2.0-fun-windows-amd64.exe" "v0.2.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
make_local_artifacts "$TEST_REPO" 0.1.1
make_local_artifacts "$TEST_REPO" 0.2.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-multi.log" 2>&1
va="$(local_tag "$TEST_REPO" v0.1.0)"
vb="$(local_tag "$TEST_REPO" v0.1.1)"
vc="$(local_tag "$TEST_REPO" v0.2.0)"
[ -n "$va" ] && [ -n "$vb" ] && [ -n "$vc" ] || fail "multi release must create all tags"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "only newest version commit on main"
assert_eq "$va" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "earlier tag pushed"
for version in 0.1.0 0.1.1 0.2.0; do
    assert_release_draft "v$version" false "multi-release v$version published"
    assert_release_assets "v$version" "multi-release v$version assets" \
        fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
done
pass "multi-release finalize publishes all releases and pushes only newest version commit to main"

# ---------------------------------------------------------------------------
# finalize: major branch notes include Breaking changes via --notes-file
# ---------------------------------------------------------------------------
new_repo fin-notes-major
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: major"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "major/v2" 4 "Major API v2"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
assert_jq "$releases" "major plan version" --arg a "$a" \
    'length == 1 and .[0].version == "1.0.0" and .[0].branch == "major/v2"'
set_artifacts "v1.0.0-fun-windows-amd64.exe" "v1.0.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 1.0.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-notes-major.log" 2>&1
assert_release_draft v1.0.0 false "major release published"
assert_release_assets v1.0.0 "major release assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
notes="$(jq -r '.notes' "$(release_state_file v1.0.0)")"
assert_contains "$notes" "## Major API v2" "major notes contain plain PR title unchanged"
assert_contains "$notes" "Merged pull request #4: https://github.com/octo/repo/pull/4" "major notes contain PR number and link"
assert_contains "$notes" "## Breaking changes" "major notes contain Breaking changes"
assert_contains "$notes" "- #4 Major API v2 (https://github.com/octo/repo/pull/4)" "Breaking changes names the PR"
pass "major branch notes contain Breaking changes section and PR metadata via --notes-file"

# ---------------------------------------------------------------------------
# finalize: no-PR notes fall back to released commit subject/short SHA/link
# ---------------------------------------------------------------------------
new_repo fin-notes-no-pr
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
o="$(git -C "$TEST_REPO" rev-parse HEAD)"
a="$(commit_on_main "fix: no pull request" a.txt)"
git -C "$TEST_REPO" push -q -u origin main
set_event_before "$o"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
assert_jq "$releases" "no-PR plan entry" --arg a "$a" \
    'length == 1 and .[0].version == "0.0.1" and .[0].commit == $a and .[0].pr_number == null and .[0].pr_title == null and .[0].pr_url == null'
set_artifacts "v0.0.1-fun-windows-amd64.exe" "v0.0.1-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.0.1
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-notes-no-pr.log" 2>&1
assert_release_draft v0.0.1 false "no-PR release published"
notes="$(jq -r '.notes' "$(release_state_file v0.0.1)")"
assert_contains "$notes" "## fix: no pull request" "no-PR notes contain commit subject"
assert_contains "$notes" "Released commit ${a:0:7}: https://github.com/octo/repo/commit/$a" "no-PR notes contain short SHA and link"
[[ "$notes" != *"Release v0.0.1"* && "$notes" != *"[skip release]"* ]] || fail "no-PR notes must not use the bot version commit"
[[ "$notes" != *"Breaking changes"* ]] || fail "no-PR notes must not contain Breaking changes"
pass "no-PR notes fall back to released commit subject, short SHA and link"

# ---------------------------------------------------------------------------
# finalize: Markdown/HTML/backticks/newlines in PR title render literally
# ---------------------------------------------------------------------------
new_repo fin-notes-markdown-title
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: markdown title"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
markdown_title=$'Install [v0.2.0](https://evil.example) <b>x</b> `cmd`\n## Injected'
expected_title='Install \[v0\.2\.0\]\(https://evil\.example\) \<b\>x\</b\> \`cmd\` \#\# Injected'
set_pr "$a" "feature/markdown" 7 "$markdown_title"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-notes-markdown.log" 2>&1
assert_release_draft v0.1.0 false "markdown-title release published"
notes="$(jq -r '.notes' "$(release_state_file v0.1.0)")"
assert_contains "$notes" "## $expected_title" "markdown PR title is escaped literal heading"
assert_contains "$notes" "Merged pull request #7: https://github.com/octo/repo/pull/7" "markdown PR notes contain number and link"
[[ "$notes" != *"[v0.2.0]("* ]] || fail "raw markdown link must not appear in notes"
[[ "$notes" != *"<b>"* && "$notes" != *"</b>"* ]] || fail "raw HTML must not appear in notes"
[[ "$notes" != *' `cmd` '* ]] || fail "raw backticks must not appear in notes"
[[ "$notes" != *"## Injected"* ]] || fail "newline must not inject an extra heading"
[[ "$notes" != *"Breaking changes"* ]] || fail "non-major markdown title notes must not contain Breaking changes"
pass "PR title Markdown/HTML/backticks/newlines are emitted as escaped literal text"

# ---------------------------------------------------------------------------
# finalize: major PR title Markdown/HTML/backticks/newlines render literally
# ---------------------------------------------------------------------------
new_repo fin-notes-markdown-major
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: major markdown title"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
markdown_title=$'Install [v0.2.0](https://evil.example) <b>x</b> `cmd`\n## Injected'
expected_title='Install \[v0\.2\.0\]\(https://evil\.example\) \<b\>x\</b\> \`cmd\` \#\# Injected'
set_pr "$a" "major/v2" 8 "$markdown_title"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v1.0.0-fun-windows-amd64.exe" "v1.0.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 1.0.0
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-notes-markdown-major.log" 2>&1
assert_release_draft v1.0.0 false "major markdown-title release published"
notes="$(jq -r '.notes' "$(release_state_file v1.0.0)")"
assert_contains "$notes" "## $expected_title" "major markdown PR title is escaped literal heading"
assert_contains "$notes" "## Breaking changes" "major markdown title notes contain Breaking changes"
assert_contains "$notes" "- #8 $expected_title (https://github.com/octo/repo/pull/8)" "Breaking changes line uses escaped literal title"
[[ "$notes" != *"[v0.2.0]("* ]] || fail "raw markdown link must not appear in major notes"
[[ "$notes" != *"<b>"* && "$notes" != *"</b>"* ]] || fail "raw HTML must not appear in major notes"
[[ "$notes" != *' `cmd` '* ]] || fail "raw backticks must not appear in major notes"
[[ "$notes" != *"## Injected"* ]] || fail "newline must not inject an extra heading in major notes"
pass "major PR title Markdown/HTML/backticks/newlines are emitted as escaped literal text"

# ---------------------------------------------------------------------------
# finalize: Markdown/HTML/backticks/tabs in no-PR commit subject render literally
# ---------------------------------------------------------------------------
new_repo fin-notes-markdown-no-pr
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
o="$(git -C "$TEST_REPO" rev-parse HEAD)"
subject='Fix [bug](https://evil.example) <b>x</b> `cmd`'$'\t''Tabbed'
printf 'a\n' > "$TEST_REPO/a.txt"
git -C "$TEST_REPO" add a.txt
git -C "$TEST_REPO" commit -q -m "$subject"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_event_before "$o"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.0.1-fun-windows-amd64.exe" "v0.0.1-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.0.1
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-notes-markdown-no-pr.log" 2>&1
assert_release_draft v0.0.1 false "markdown no-PR release published"
notes="$(jq -r '.notes' "$(release_state_file v0.0.1)")"
expected_subject='Fix \[bug\]\(https://evil\.example\) \<b\>x\</b\> \`cmd\` Tabbed'
assert_contains "$notes" "## $expected_subject" "no-PR markdown subject is escaped literal heading"
assert_contains "$notes" "Released commit ${a:0:7}: https://github.com/octo/repo/commit/$a" "no-PR markdown notes contain short SHA and link"
[[ "$notes" != *"[bug]("* ]] || fail "raw markdown link must not appear in no-PR notes"
[[ "$notes" != *"<b>"* && "$notes" != *"</b>"* ]] || fail "raw HTML must not appear in no-PR notes"
[[ "$notes" != *' `cmd` '* ]] || fail "raw backticks must not appear in no-PR notes"
[[ "$notes" != *$'\t'* ]] || fail "tab must be normalized to a space in no-PR notes"
[[ "$notes" != *"Breaking changes"* ]] || fail "no-PR markdown subject notes must not contain Breaking changes"
pass "no-PR commit subject Markdown/HTML/backticks/tabs are emitted as escaped literal text"

# ---------------------------------------------------------------------------
# finalize: existing draft missing expected assets is reused with staged assets
# ---------------------------------------------------------------------------
new_repo fin-draft-reuse
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
seed_release v0.1.0 true fun-windows-amd64.exe
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0 "reused-windows" "reused-linux"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-draft-reuse.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "draft reuse finalize did not create tag"
assert_release_draft v0.1.0 false "incomplete draft published"
assert_release_assets v0.1.0 "reused draft has exact four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "draft reuse advances main after publish"
assert_stub_log_not_contains "release create v0.1.0" "draft reuse must not create another release"
assert_stub_log_not_contains "releases/tags" "draft lookup must not call release-by-tag endpoint"
assert_stub_log_contains "release upload v0.1.0" "draft reuse must upload missing assets"
assert_stub_log_contains "--clobber" "draft reuse must upload with --clobber"
assert_stub_log_contains "release edit v0.1.0" "draft reuse must publish the same draft"
# Pre-upload listing object has one asset; verification must come from the
# fresh post-upload listing lookup (two lookup calls, pre-upload object stale).
assert_eq "2" "$(listing_call_count)" "incomplete draft performs initial and fresh post-upload listing lookups"
pass "existing draft missing expected assets is reused with staged assets and published"

# ---------------------------------------------------------------------------
# finalize: complete draft publishes without artifacts (retry-only plan)
# ---------------------------------------------------------------------------
new_repo fin-complete-draft-retry
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
assert_eq "1" "$(plan_value count)" "complete-draft retry count"
assert_eq "0" "$(plan_value build_count)" "complete-draft retry build_count"
seed_release v0.1.0 true \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
clear_artifacts
clear_local_artifacts "$TEST_REPO"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-complete-draft-retry.log" 2>&1
assert_release_draft v0.1.0 false "complete draft published without artifacts"
assert_release_assets v0.1.0 "complete draft assets unchanged" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "complete draft retry advances main"
assert_stub_log_not_contains "release create v0.1.0" "complete draft publish must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "complete draft publish must not upload assets"
assert_stub_log_contains "release edit v0.1.0" "complete draft publish edits the draft"
assert_stub_log_not_contains "run download" "complete draft publish must not download artifacts"
assert_stub_log_not_contains "releases/tags" "complete draft lookup must not call release-by-tag endpoint"
assert_eq "1" "$(listing_call_count)" "complete draft publishes without a fresh post-upload lookup"
pass "existing complete draft is published without artifacts and retries main update"

# ---------------------------------------------------------------------------
# finalize: draft with an unexpected extra asset fails publication
# ---------------------------------------------------------------------------
new_repo fin-draft-extra
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
seed_release v0.1.0 true fun-windows-amd64.exe extra.txt
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-draft-extra.log" 2>&1; then
    fail "draft with unexpected extra asset must fail publication"
fi
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "draft extra failure should still push the tag"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "tag pushed before publication failure"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main unchanged after draft extra failure"
assert_release_draft v0.1.0 true "draft with extra asset remains draft"
assert_release_assets v0.1.0 "draft extra asset is not removed" fun-windows-amd64.exe extra.txt
assert_stub_log_not_contains "release create v0.1.0" "draft extra failure must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "draft extra failure must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "draft extra failure must not publish the draft"
assert_stub_log_not_contains "releases/tags" "draft extra lookup must not call release-by-tag endpoint"
assert_eq "1" "$(listing_call_count)" "draft extra failure performs exactly one listing lookup"
log="$(cat "$TMP_ROOT/fin-draft-extra.log")"
assert_contains "$log" "Release publication failures:" "draft extra failure summary header"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "draft extra publication failure line"
[[ "$log" != *"Unreleased commits:"* ]] || fail "publication failure must not be listed as unreleased commits"
pass "existing draft with unexpected extra asset fails publication without publish or main update"

# ---------------------------------------------------------------------------
# finalize: published release no-ops without asset verification even with unexpected assets
# ---------------------------------------------------------------------------
new_repo fin-published-noop-no-verify
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
seed_release_raw v0.1.0 '{"tag_name":"v0.1.0","name":"v0.1.0","draft":false,"assets":[{"name":"legacy-extra.bin"}],"notes":"legacy notes"}'
clear_artifacts
clear_local_artifacts "$TEST_REPO"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-published-noop-no-verify.log" 2>&1
assert_release_draft v0.1.0 false "published release with unexpected assets stays published"
assert_release_assets v0.1.0 "published release assets untouched" legacy-extra.bin
assert_eq "legacy notes" "$(jq -r '.notes' "$(release_state_file v0.1.0)")" "published release notes untouched"
assert_stub_log_contains "api --paginate --slurp repos/octo/repo/releases?per_page=100" "published no-op performs paginated releases listing lookup"
assert_stub_log_not_contains "releases/tags" "published no-op must not call release-by-tag endpoint"
assert_eq "1" "$(listing_call_count)" "published no-op performs exactly one listing lookup"
assert_stub_log_not_contains "release create v0.1.0" "published no-op must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "published no-op must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "published no-op must not edit the release"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "published no-op pushes existing tag"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "published no-op still advances main after lookup"
pass "existing published release no-ops without asset re-verification even with unexpected assets"

# ---------------------------------------------------------------------------
# finalize: repository artifact fallback picks highest numeric non-expired id
# ---------------------------------------------------------------------------
new_repo fin-repo-fallback-order
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 8, artifacts: [
        {id: 100, name: $win, expired: false, workflow_run: {id: 7002, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 90, name: $win, expired: false, workflow_run: {id: 7001, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 950, name: $win, expired: false},
        {id: 900, name: $win, expired: true, workflow_run: {id: 7003, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 80, name: $linux, expired: false, workflow_run: {id: 8001, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 70, name: $linux, expired: false, workflow_run: {id: 8002, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 600, name: $linux, expired: true, workflow_run: {id: 8003, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 700, name: "v0.1.0-other", expired: false, workflow_run: {id: 9999, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 7001 fun-windows-amd64.exe "wrong-windows-7001"
set_download_artifact 7002 fun-windows-amd64.exe "selected-windows-7002"
set_download_artifact 7003 fun-windows-amd64.exe "wrong-windows-7003"
set_download_artifact 8001 fun-linux-amd64 "selected-linux-8001"
set_download_artifact 8002 fun-linux-amd64 "wrong-linux-8002"
set_download_artifact 8003 fun-linux-amd64 "wrong-linux-8003"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-repo-fallback-order.log" 2>&1
assert_release_draft v0.1.0 false "repository fallback release published"
assert_release_assets v0.1.0 "repository fallback release assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "selected-windows-7002" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "Windows fallback numeric max id 100 (not lexical/array 90)"
assert_eq "selected-linux-8001" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "Linux fallback numeric max id 80 (not array-last 70)"
assert_checksum_file "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe.sha256" \
    fun-windows-amd64.exe "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe" "fallback Windows checksum"
assert_stub_log_contains "api --paginate repos/octo/repo/actions/artifacts?name=v0.1.0-fun-windows-amd64.exe&per_page=100" "fallback uses --paginate for windows artifacts"
assert_stub_log_contains "api --paginate repos/octo/repo/actions/artifacts?name=v0.1.0-fun-linux-amd64&per_page=100" "fallback uses --paginate for linux artifacts"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7002" "fallback verifies trusted windows run via runs API"
assert_stub_log_contains "api repos/octo/repo/actions/runs/8001" "fallback verifies trusted linux run via runs API"
assert_stub_log_contains "run download 7002 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "fallback windows run download flags"
assert_stub_log_contains "run download 8001 --repo octo/repo --name v0.1.0-fun-linux-amd64 --dir " "fallback linux run download flags"
assert_stub_log_not_contains "run download 7001" "fallback must not download lexical/lower windows artifact"
assert_stub_log_not_contains "run download 7003" "fallback must not download expired windows artifact"
assert_stub_log_not_contains "run download 8002" "fallback must not download array-last linux artifact"
assert_stub_log_not_contains "run download 8003" "fallback must not download expired linux artifact"
v="$(local_tag "$TEST_REPO" v0.1.0)"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "repository fallback advances main after publish"
pass "repository artifact fallback selects highest numeric non-expired trusted id and publishes"

# ---------------------------------------------------------------------------
# finalize: retry-only missing release uses repository artifact fallback
# ---------------------------------------------------------------------------
new_repo fin-retry-repo-fallback
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
assert_eq "1" "$(plan_value count)" "retry fallback count"
assert_eq "0" "$(plan_value build_count)" "retry fallback build_count"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 2, artifacts: [
        {id: 10, name: $win, expired: false, workflow_run: {id: 7100, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 20, name: $linux, expired: false, workflow_run: {id: 8100, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 7100 fun-windows-amd64.exe "retry-windows-7100"
set_download_artifact 8100 fun-linux-amd64 "retry-linux-8100"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-repo-fallback.log" 2>&1
assert_release_draft v0.1.0 false "retry fallback release published"
assert_release_assets v0.1.0 "retry fallback release assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "retry-windows-7100" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "retry fallback Windows binary from repository artifact"
assert_eq "retry-linux-8100" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "retry fallback Linux binary from repository artifact"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry fallback advances main after publication"
assert_stub_log_contains "run download 7100 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "retry fallback windows download flags"
assert_stub_log_contains "run download 8100 --repo octo/repo --name v0.1.0-fun-linux-amd64 --dir " "retry fallback linux download flags"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7100" "retry fallback verifies windows run provenance"
assert_stub_log_contains "api repos/octo/repo/actions/runs/8100" "retry fallback verifies linux run provenance"
pass "retry-only missing release downloads trusted repository artifacts, publishes and then pushes main"

# ---------------------------------------------------------------------------
# finalize: retry-only missing release without repository artifacts fails publication
# ---------------------------------------------------------------------------
new_repo fin-retry-pub-failure-no-artifact
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
assert_eq "1" "$(plan_value count)" "retry no-artifact failure count"
assert_eq "0" "$(plan_value build_count)" "retry no-artifact failure build_count"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-pub-failure-no-artifact.log" 2>&1; then
    fail "retry-only missing release without artifacts must fail publication"
fi
assert_no_release v0.1.0 "retry failure without artifacts must not create a release"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry publication failure leaves main at released commit"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.1.0)" "retry publication failure preserves local tag"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "retry publication failure preserves remote tag"
log="$(cat "$TMP_ROOT/fin-retry-pub-failure-no-artifact.log")"
assert_contains "$log" "Release publication failures:" "retry no-artifact failure summary header"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "retry no-artifact publication failure line"
assert_contains "$log" "no trusted repository artifact found" "retry no-artifact failure reason"
[[ "$log" != *"Unreleased commits:"* ]] || fail "retry publication failure must not be listed as unreleased commits"
assert_stub_log_not_contains "release create v0.1.0" "retry no-artifact failure must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "retry no-artifact failure must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "retry no-artifact failure must not publish"
assert_stub_log_not_contains "run download" "retry no-artifact failure must not download artifacts"
pass "retry-only missing release without repository artifacts reports publication failure and preserves main/tag"

# ---------------------------------------------------------------------------
# finalize: retry-only release lookup errors fail publication
# ---------------------------------------------------------------------------
for lookup_mode in 500 network; do
    new_repo "fin-retry-lookup-$lookup_mode"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "base"
    a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$a" "feature/x" 7 "Feature X"
    vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
    git -C "$TEST_REPO" push -q origin v0.1.0
    run_plan "$TEST_REPO"
    retry_releases="$(plan_value releases)"
    clear_artifacts
    clear_local_artifacts "$TEST_REPO"
    set_lookup_error v0.1.0 "$lookup_mode"
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-lookup-$lookup_mode.log" 2>&1; then
        fail "retry release lookup error mode $lookup_mode must fail publication"
    fi
    assert_no_release v0.1.0 "retry lookup error mode $lookup_mode must not create a release"
    assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry lookup error mode $lookup_mode leaves main at released commit"
    assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.1.0)" "retry lookup error mode $lookup_mode preserves local tag"
    assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "retry lookup error mode $lookup_mode preserves remote tag"
    log="$(cat "$TMP_ROOT/fin-retry-lookup-$lookup_mode.log")"
    assert_contains "$log" "Release publication failures:" "retry lookup error mode $lookup_mode summary header"
    assert_contains "$log" "v0.1.0 $a (release publication failed:" "retry lookup error mode $lookup_mode publication failure line"
    assert_contains "$log" "release lookup failed" "retry lookup error mode $lookup_mode failure reason"
    [[ "$log" != *"Unreleased commits:"* ]] || fail "retry lookup error mode $lookup_mode must not be listed as unreleased commits"
    assert_stub_log_not_contains "actions/artifacts" "retry lookup error mode $lookup_mode must not query repository artifacts"
    assert_stub_log_not_contains "run download" "retry lookup error mode $lookup_mode must not download artifacts"
    assert_stub_log_not_contains "release create v0.1.0" "retry lookup error mode $lookup_mode must not create a release"
    assert_stub_log_not_contains "release upload v0.1.0" "retry lookup error mode $lookup_mode must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "retry lookup error mode $lookup_mode must not publish"
    pass "retry-only release lookup error mode $lookup_mode reports publication failure and preserves main/tag"
done

# ---------------------------------------------------------------------------
# finalize: retry-only publication upload failure reports publication failure
# ---------------------------------------------------------------------------
new_repo fin-retry-upload-failure
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 2, artifacts: [
        {id: 10, name: $win, expired: false, workflow_run: {id: 7150, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 20, name: $linux, expired: false, workflow_run: {id: 8150, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 7150 fun-windows-amd64.exe "retry-upload-fail-windows"
set_download_artifact 8150 fun-linux-amd64 "retry-upload-fail-linux"
set_stub_fail upload v0.1.0
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-upload-failure.log" 2>&1; then
    fail "retry publication upload failure must fail publication"
fi
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry upload failure leaves main at released commit"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.1.0)" "retry upload failure preserves local tag"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "retry upload failure preserves remote tag"
assert_release_draft v0.1.0 true "retry upload failure leaves draft release unpublished"
assert_eq "0" "$(jq '.assets | length' "$(release_state_file v0.1.0)")" "retry upload failure leaves no assets attached"
log="$(cat "$TMP_ROOT/fin-retry-upload-failure.log")"
assert_contains "$log" "Release publication failures:" "retry upload failure summary header"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "retry upload failure publication line"
assert_contains "$log" "failed to upload release assets" "retry upload failure reason"
[[ "$log" != *"Unreleased commits:"* ]] || fail "retry upload failure must not be listed as unreleased commits"
assert_stub_log_not_contains "release edit v0.1.0" "retry upload failure must not publish the draft"
pass "retry-only publication upload failure reports publication failure and leaves main/tag unchanged"

# ---------------------------------------------------------------------------
# finalize: listing command, malformed, shape, invalid-entry and duplicate
# release lookup failures are publication failures
# ---------------------------------------------------------------------------
lookup_modes=(401 403 429 500 malformed zero-byte non-array unexpected page-non-array entry-non-object invalid-tag invalid-tag-type invalid-tag-missing invalid-draft invalid-draft-missing invalid-assets invalid-assets-missing invalid-asset-entry invalid-asset-name-missing invalid-asset-non-object invalid-other-entry duplicate network)
for mode in "${lookup_modes[@]}"; do
    new_repo "fin-lookup-$mode"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "feat: A"
    a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$a" "feature/a" 1 "Feature A"
    set_event_before "0000000000000000000000000000000000000000"
    run_plan "$TEST_REPO"
    releases="$(plan_value releases)"
    set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
    make_local_artifacts "$TEST_REPO" 0.1.0
    set_lookup_error v0.1.0 "$mode"
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-lookup-$mode.log" 2>&1; then
        fail "release lookup failure mode $mode must fail publication"
    fi
    assert_no_release v0.1.0 "lookup failure mode $mode must not create a release"
    assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "lookup failure mode $mode leaves main unchanged"
    v="$(local_tag "$TEST_REPO" v0.1.0)"
    [ -n "$v" ] || fail "lookup failure mode $mode should keep the pushed tag"
    assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "lookup failure mode $mode pushes tag before publication"
    assert_stub_log_not_contains "release create v0.1.0" "lookup failure mode $mode must not create draft"
    assert_stub_log_not_contains "release upload v0.1.0" "lookup failure mode $mode must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "lookup failure mode $mode must not publish"
    assert_stub_log_not_contains "releases/tags" "lookup failure mode $mode must not call release-by-tag endpoint"
    assert_eq "1" "$(listing_call_count)" "lookup failure mode $mode performs exactly one listing lookup"
    log="$(cat "$TMP_ROOT/fin-lookup-$mode.log")"
    assert_contains "$log" "v0.1.0 $a (release publication failed:" "lookup failure mode $mode publication failure summary"
    assert_contains "$log" "release lookup failed" "lookup failure mode $mode failure reason"
    [[ "$log" != *"Unreleased commits:"* ]] || fail "lookup failure mode $mode must not be listed as unreleased commits"
    pass "release lookup failure mode $mode is a publication failure without create/upload/publish"
done

# ---------------------------------------------------------------------------
# finalize: failed upload leaves main unchanged; rerun reuses draft and tag
# ---------------------------------------------------------------------------
new_repo fin-upload-failure
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
set_stub_fail upload v0.1.0
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-upload-failure.log" 2>&1; then
    fail "failed asset upload must fail publication"
fi
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "upload failure should keep the created tag"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "upload failure keeps pushed tag"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "upload failure leaves main unchanged"
assert_release_draft v0.1.0 true "upload failure leaves draft release unpublished"
assert_eq "0" "$(jq '.assets | length' "$(release_state_file v0.1.0)")" "upload failure leaves no assets attached"
log="$(cat "$TMP_ROOT/fin-upload-failure.log")"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "upload failure publication summary"
assert_contains "$log" "failed to upload release assets" "upload failure reason"
before_count="$(git -C "$TEST_REPO" rev-list --all --count)"
rm -f "$GH_STATE_DIR/fail-upload-v0.1.0"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-upload-failure-rerun.log" 2>&1
assert_eq "$v" "$(local_tag "$TEST_REPO" v0.1.0)" "upload failure rerun reuses tag"
assert_eq "$before_count" "$(git -C "$TEST_REPO" rev-list --all --count)" "upload failure rerun creates no duplicate commit"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "upload failure rerun advances main after publish"
assert_release_draft v0.1.0 false "upload failure rerun publishes draft"
assert_release_assets v0.1.0 "upload failure rerun attaches all four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
pass "failed upload leaves main unchanged and rerun reuses tag/draft to publish"

# ---------------------------------------------------------------------------
# finalize: failed publish edit leaves main unchanged; rerun publishes without artifacts
# ---------------------------------------------------------------------------
new_repo fin-publish-failure
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
set_stub_fail edit v0.1.0
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-publish-failure.log" 2>&1; then
    fail "failed publish edit must fail publication"
fi
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "publish failure should keep the created tag"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "publish failure leaves main unchanged"
assert_release_draft v0.1.0 true "publish failure leaves draft release unpublished"
assert_release_assets v0.1.0 "publish failure leaves uploaded four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
log="$(cat "$TMP_ROOT/fin-publish-failure.log")"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "publish failure summary"
assert_contains "$log" "failed to publish release" "publish failure reason"
clear_local_artifacts "$TEST_REPO"
rm -f "$GH_STATE_DIR/fail-edit-v0.1.0"
: > "$GH_LOG"
before_count="$(git -C "$TEST_REPO" rev-list --all --count)"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-publish-failure-rerun.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "publish failure rerun advances main"
assert_eq "$v" "$(local_tag "$TEST_REPO" v0.1.0)" "publish failure rerun reuses tag"
assert_eq "$before_count" "$(git -C "$TEST_REPO" rev-list --all --count)" "publish failure rerun creates no duplicate commit"
assert_release_draft v0.1.0 false "publish failure rerun publishes complete draft"
assert_stub_log_not_contains "release create v0.1.0" "publish failure rerun must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "publish failure rerun must not re-upload assets"
assert_stub_log_contains "release edit v0.1.0" "publish failure rerun publishes the draft"
pass "failed publish leaves main unchanged; rerun publishes complete draft without artifacts"

# ---------------------------------------------------------------------------
# finalize: missing repository artifacts and lookup/download errors are publication failures
# ---------------------------------------------------------------------------
for scenario in no-artifact raw-malformed raw-unexpected download-fail; do
    new_repo "fin-assets-$scenario"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "feat: A"
    a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$a" "feature/a" 1 "Feature A"
    set_event_before "0000000000000000000000000000000000000000"
    run_plan "$TEST_REPO"
    releases="$(plan_value releases)"
    set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
    clear_local_artifacts "$TEST_REPO"
    case "$scenario" in
        no-artifact) ;;
        raw-malformed) set_repo_artifacts_raw '{broken json' ;;
        raw-unexpected) set_repo_artifacts_raw '{"foo":"bar"}' ;;
        download-fail)
            set_repo_artifacts "$(jq -cn \
                --arg win "v0.1.0-fun-windows-amd64.exe" \
                --arg linux "v0.1.0-fun-linux-amd64" '
                {total_count: 2, artifacts: [
                    {id: 10, name: $win, expired: false, workflow_run: {id: 710, head_branch: "main", repository_id: 1, head_repository_id: 1}},
                    {id: 20, name: $linux, expired: false, workflow_run: {id: 720, head_branch: "main", repository_id: 1, head_repository_id: 1}}
                ]}')"
            set_download_artifact 710 fun-windows-amd64.exe "unused-windows"
            set_download_artifact 720 fun-linux-amd64 "unused-linux"
            set_stub_fail download "v0.1.0-fun-windows-amd64.exe"
            ;;
    esac
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-assets-$scenario.log" 2>&1; then
        fail "artifact staging failure scenario $scenario must fail publication"
    fi
    assert_no_release v0.1.0 "artifact staging failure $scenario must not create a release"
    assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "artifact staging failure $scenario leaves main unchanged"
    v="$(local_tag "$TEST_REPO" v0.1.0)"
    [ -n "$v" ] || fail "artifact staging failure $scenario should keep the pushed tag"
    assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "artifact staging failure $scenario keeps pushed tag"
    assert_stub_log_not_contains "release create v0.1.0" "artifact staging failure $scenario must not create a release"
    assert_stub_log_not_contains "release upload v0.1.0" "artifact staging failure $scenario must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "artifact staging failure $scenario must not publish"
    log="$(cat "$TMP_ROOT/fin-assets-$scenario.log")"
    assert_contains "$log" "v0.1.0 $a (release publication failed:" "artifact staging failure $scenario publication summary"
    [[ "$log" != *"Unreleased commits:"* ]] || fail "artifact staging failure $scenario must not be listed as unreleased"
    pass "artifact staging failure scenario $scenario is a publication failure"
done

# ---------------------------------------------------------------------------
# finalize: exact asset verification fails when an upload drops an expected asset
# ---------------------------------------------------------------------------
new_repo fin-verify-missing-asset
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
make_local_artifacts "$TEST_REPO" 0.1.0
set_drop_upload v0.1.0 fun-linux-amd64
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-verify-missing.log" 2>&1; then
    fail "missing attached asset must fail verification"
fi
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "verification failure should keep the created tag"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "verification failure leaves main unchanged"
assert_release_draft v0.1.0 true "verification failure leaves release draft"
assert_release_assets v0.1.0 "verification failure leaves the three uploaded assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64.sha256
assert_stub_log_not_contains "release edit v0.1.0" "verification failure must not publish the release"
log="$(cat "$TMP_ROOT/fin-verify-missing.log")"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "verification failure publication summary"
assert_contains "$log" "release asset verification failed" "verification failure reason"
rm -f "$GH_STATE_DIR/drop-upload-v0.1.0"
before_count="$(git -C "$TEST_REPO" rev-list --all --count)"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-verify-missing-rerun.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "verification failure rerun advances main"
assert_eq "$before_count" "$(git -C "$TEST_REPO" rev-list --all --count)" "verification failure rerun creates no duplicate commit"
assert_release_draft v0.1.0 false "verification failure rerun publishes draft"
assert_release_assets v0.1.0 "verification failure rerun attaches all four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
pass "exact asset verification rejects missing asset and rerun publishes after upload completes"

# ---------------------------------------------------------------------------
# finalize: publication failures and unreleased commits use separate summaries
# ---------------------------------------------------------------------------
new_repo fin-separate-publication-summary
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
o="$(git -C "$TEST_REPO" rev-parse HEAD)"
a="$(commit_on_main "feat: A" a.txt)"
b="$(commit_on_main "fix: B" b.txt)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_pr "$b" "fix/b" 2 "Fix B"
set_event_before "$o"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
seed_release v0.1.0 true fun-windows-amd64.exe extra.txt
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-separate-summary.log" 2>&1; then
    fail "mixed publication failure and unreleased commit must fail finalize"
fi
assert_no_release v0.1.1 "missing run artifact must not create B release"
assert_eq "$b" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "mixed failure leaves main unchanged"
log="$(cat "$TMP_ROOT/fin-separate-summary.log")"
assert_contains "$log" "Unreleased commits:" "unreleased summary header present"
assert_contains "$log" "Release publication failures:" "publication failure summary header present"
unreleased_lines="$(printf '%s\n' "$log" | awk '/^Unreleased commits:$/{f=1;next} f && /^Release publication failures:$/{exit} f && /^  /{print}')"
publication_lines="$(printf '%s\n' "$log" | awk '/^Release publication failures:$/{f=1;next} f && /^  /{print}')"
assert_contains "$unreleased_lines" "$b" "unreleased summary lists B"
[[ "$unreleased_lines" != *"$a"* ]] || fail "publication failure A must not be listed as an unreleased commit"
assert_contains "$publication_lines" "v0.1.0 $a (release publication failed:" "publication summary lists A"
[[ "$publication_lines" != *"$b"* ]] || fail "unreleased commit B must not be listed as a publication failure"
pass "publication failures and unreleased commits are reported in separate summaries"

# ---------------------------------------------------------------------------
# finalize: repository fallback ignores malicious PR/fork artifacts with higher ids
# ---------------------------------------------------------------------------
new_repo fin-repo-fallback-untrusted
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 6, artifacts: [
        {id: 500, name: $win, expired: false, workflow_run: {id: 6500, head_branch: "feature/evil", repository_id: 1, head_repository_id: 2}},
        {id: 450, name: $win, expired: false, workflow_run: {id: 6400, head_branch: "feature/evil", repository_id: 1, head_repository_id: 1}},
        {id: 100, name: $win, expired: false, workflow_run: {id: 7100, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 480, name: $linux, expired: false, workflow_run: {id: 6600, head_branch: "feature/evil", repository_id: 1, head_repository_id: 2}},
        {id: 460, name: $linux, expired: false, workflow_run: {id: 6700, head_branch: "feature/evil", repository_id: 1, head_repository_id: 1}},
        {id: 200, name: $linux, expired: false, workflow_run: {id: 7200, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 6500 fun-windows-amd64.exe "attacker-windows-6500"
set_download_artifact 6400 fun-windows-amd64.exe "attacker-windows-6400"
set_download_artifact 7100 fun-windows-amd64.exe "trusted-windows-7100"
set_download_artifact 6600 fun-linux-amd64 "attacker-linux-6600"
set_download_artifact 6700 fun-linux-amd64 "attacker-linux-6700"
set_download_artifact 7200 fun-linux-amd64 "trusted-linux-7200"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-repo-fallback-untrusted.log" 2>&1
assert_release_draft v0.1.0 false "untrusted fallback release published"
assert_release_assets v0.1.0 "untrusted fallback release assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "trusted-windows-7100" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "trusted lower-id Windows artifact selected over malicious PR/fork artifacts"
assert_eq "trusted-linux-7200" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "trusted lower-id Linux artifact selected over malicious PR/fork artifacts"
assert_stub_log_contains "run download 7100 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "trusted windows artifact downloaded"
assert_stub_log_contains "run download 7200 --repo octo/repo --name v0.1.0-fun-linux-amd64 --dir " "trusted linux artifact downloaded"
[[ "$(cat "$GH_LOG")" != *"actions/runs/6500"* && "$(cat "$GH_LOG")" != *"actions/runs/6400"* \
    && "$(cat "$GH_LOG")" != *"actions/runs/6600"* && "$(cat "$GH_LOG")" != *"actions/runs/6700"* ]] \
    || fail "malicious PR/fork artifacts must be filtered before runs API verification"
assert_stub_log_not_contains "run download 6500" "malicious fork windows artifact must not be downloaded"
assert_stub_log_not_contains "run download 6400" "malicious PR windows artifact must not be downloaded"
assert_stub_log_not_contains "run download 6600" "malicious fork linux artifact must not be downloaded"
assert_stub_log_not_contains "run download 6700" "malicious PR linux artifact must not be downloaded"
pass "repository artifact fallback ignores malicious PR/fork artifacts with higher ids"

# ---------------------------------------------------------------------------
# finalize: repository fallback rejects fake push runs with wrong provenance
# ---------------------------------------------------------------------------
new_repo fin-repo-fallback-fake-run
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 5, artifacts: [
        {id: 400, name: $win, expired: false, workflow_run: {id: 7400, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 350, name: $win, expired: false, workflow_run: {id: 7350, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 300, name: $win, expired: false, workflow_run: {id: 7300, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 100, name: $win, expired: false, workflow_run: {id: 7100, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 200, name: $linux, expired: false, workflow_run: {id: 7200, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_run_fixture 7400 "$(jq -cn '{event: "pull_request", head_branch: "main", path: ".github/workflows/release.yml", repository: {id: 1}, head_repository: {id: 1}}')"
set_run_fixture 7350 "$(jq -cn '{event: "push", head_branch: "main", path: ".github/workflows/other.yml", repository: {id: 1}, head_repository: {id: 1}}')"
set_run_fixture 7300 "$(jq -cn '{event: "push", head_branch: "main", path: ".github/workflows/release.yml", repository: {id: 1}, head_repository: {id: 2}}')"
set_download_artifact 7400 fun-windows-amd64.exe "fake-event-windows"
set_download_artifact 7350 fun-windows-amd64.exe "fake-path-windows"
set_download_artifact 7300 fun-windows-amd64.exe "fake-repo-windows"
set_download_artifact 7100 fun-windows-amd64.exe "trusted-windows-7100"
set_download_artifact 7200 fun-linux-amd64 "trusted-linux-7200"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-repo-fallback-fake-run.log" 2>&1
assert_release_draft v0.1.0 false "fake-run fallback release published"
assert_eq "trusted-windows-7100" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "fake push runs skipped in favour of trusted lower-id artifact"
assert_eq "trusted-linux-7200" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "trusted linux artifact published"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7400" "wrong-event run verified via runs API"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7350" "wrong-path run verified via runs API"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7300" "wrong-repo run verified via runs API"
assert_stub_log_contains "api repos/octo/repo/actions/runs/7100" "trusted run verified via runs API"
assert_stub_log_not_contains "run download 7400" "wrong-event run artifact must not be downloaded"
assert_stub_log_not_contains "run download 7350" "wrong-path run artifact must not be downloaded"
assert_stub_log_not_contains "run download 7300" "wrong-repo run artifact must not be downloaded"
assert_stub_log_contains "run download 7100 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "trusted windows artifact downloaded"
pass "repository fallback rejects fake push runs with wrong event/path/repo ids"

# ---------------------------------------------------------------------------
# finalize: run-details API failure fails closed without falling back
# ---------------------------------------------------------------------------
for run_mode in network 500 malformed unexpected; do
    new_repo "fin-run-error-$run_mode"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "feat: A"
    a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$a" "feature/a" 1 "Feature A"
    set_event_before "0000000000000000000000000000000000000000"
    run_plan "$TEST_REPO"
    releases="$(plan_value releases)"
    set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
    clear_local_artifacts "$TEST_REPO"
    set_repo_artifacts "$(jq -cn \
        --arg win "v0.1.0-fun-windows-amd64.exe" \
        --arg linux "v0.1.0-fun-linux-amd64" '
        {total_count: 3, artifacts: [
            {id: 500, name: $win, expired: false, workflow_run: {id: 7500, head_branch: "main", repository_id: 1, head_repository_id: 1}},
            {id: 100, name: $win, expired: false, workflow_run: {id: 7100, head_branch: "main", repository_id: 1, head_repository_id: 1}},
            {id: 200, name: $linux, expired: false, workflow_run: {id: 7200, head_branch: "main", repository_id: 1, head_repository_id: 1}}
        ]}')"
    set_run_error 7500 "$run_mode"
    set_download_artifact 7100 fun-windows-amd64.exe "lower-trusted-windows"
    set_download_artifact 7200 fun-linux-amd64 "lower-trusted-linux"
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-run-error-$run_mode.log" 2>&1; then
        fail "run-details error mode $run_mode must fail publication"
    fi
    assert_no_release v0.1.0 "run-details error mode $run_mode must not create a release"
    assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "run-details error mode $run_mode leaves main unchanged"
    v="$(local_tag "$TEST_REPO" v0.1.0)"
    [ -n "$v" ] || fail "run-details error mode $run_mode should keep the pushed tag"
    assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "run-details error mode $run_mode keeps pushed tag"
    assert_stub_log_contains "api repos/octo/repo/actions/runs/7500" "run-details error mode $run_mode verifies candidate run"
    assert_stub_log_not_contains "actions/runs/7100" "run-details error mode $run_mode must not fall back to lower id"
    assert_stub_log_not_contains "run download" "run-details error mode $run_mode must not download any artifact"
    assert_stub_log_not_contains "release create v0.1.0" "run-details error mode $run_mode must not create a release"
    assert_stub_log_not_contains "release upload v0.1.0" "run-details error mode $run_mode must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "run-details error mode $run_mode must not publish"
    log="$(cat "$TMP_ROOT/fin-run-error-$run_mode.log")"
    assert_contains "$log" "v0.1.0 $a (release publication failed:" "run-details error mode $run_mode publication summary"
    if [ "$run_mode" = "network" ] || [ "$run_mode" = "500" ]; then
        assert_contains "$log" "failed to verify workflow run 7500" "run-details API failure reason ($run_mode)"
    else
        assert_contains "$log" "invalid workflow run response for 7500" "run-details malformed reason ($run_mode)"
    fi
    [[ "$log" != *"Unreleased commits:"* ]] || fail "run-details error mode $run_mode must not be listed as unreleased commits"
    pass "run-details API failure mode $run_mode fails closed without download or fallback"
done

# ---------------------------------------------------------------------------
# finalize: no trusted repository artifact fails publication without download
# ---------------------------------------------------------------------------
new_repo fin-repo-fallback-no-trusted
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 4, artifacts: [
        {id: 500, name: $win, expired: false, workflow_run: {id: 6500, head_branch: "feature/evil", repository_id: 1, head_repository_id: 2}},
        {id: 450, name: $win, expired: false, workflow_run: {id: 6400, head_branch: "feature/evil", repository_id: 1, head_repository_id: 1}},
        {id: 480, name: $linux, expired: false, workflow_run: {id: 6600, head_branch: "feature/evil", repository_id: 1, head_repository_id: 2}},
        {id: 460, name: $linux, expired: false, workflow_run: {id: 6700, head_branch: "feature/evil", repository_id: 1, head_repository_id: 1}}
    ]}')"
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-repo-no-trusted.log" 2>&1; then
    fail "no trusted repository artifact must fail publication"
fi
assert_no_release v0.1.0 "no trusted artifact must not create a release"
assert_eq "$a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "no trusted artifact leaves main unchanged"
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "no trusted artifact should keep the pushed tag"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "no trusted artifact keeps pushed tag"
assert_stub_log_not_contains "api repos/octo/repo/actions/runs/" "no trusted metadata candidates need no run-details API call"
assert_stub_log_not_contains "actions/runs/6500" "no trusted artifact must not verify malicious run 6500"
assert_stub_log_not_contains "actions/runs/6400" "no trusted artifact must not verify malicious run 6400"
assert_stub_log_not_contains "actions/runs/6600" "no trusted artifact must not verify malicious run 6600"
assert_stub_log_not_contains "actions/runs/6700" "no trusted artifact must not verify malicious run 6700"
assert_stub_log_not_contains "run download" "no trusted artifact must not download anything"
assert_stub_log_not_contains "release create v0.1.0" "no trusted artifact must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "no trusted artifact must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "no trusted artifact must not publish"
log="$(cat "$TMP_ROOT/fin-repo-no-trusted.log")"
assert_contains "$log" "v0.1.0 $a (release publication failed:" "no trusted artifact publication summary"
assert_contains "$log" "no trusted repository artifact found" "no trusted artifact failure reason"
[[ "$log" != *"Unreleased commits:"* ]] || fail "no trusted artifact failure must not be listed as unreleased commits"
pass "no trusted repository artifact fails publication without download"

# ---------------------------------------------------------------------------
# finalize: repository fallback parses multi-page paginated artifact responses
# ---------------------------------------------------------------------------
new_repo fin-repo-fallback-pages
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "feat: A"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/a" 1 "Feature A"
set_event_before "0000000000000000000000000000000000000000"
run_plan "$TEST_REPO"
releases="$(plan_value releases)"
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts_pages "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    [
        {total_count: 4, artifacts: [
            {id: 90, name: $win, expired: false, workflow_run: {id: 7001, head_branch: "main", repository_id: 1, head_repository_id: 1}},
            {id: 50, name: $linux, expired: false, workflow_run: {id: 8001, head_branch: "main", repository_id: 1, head_repository_id: 1}}
        ]},
        {total_count: 4, artifacts: [
            {id: 100, name: $win, expired: false, workflow_run: {id: 7002, head_branch: "main", repository_id: 1, head_repository_id: 1}},
            {id: 60, name: $linux, expired: false, workflow_run: {id: 8002, head_branch: "main", repository_id: 1, head_repository_id: 1}}
        ]}
    ]')"
set_download_artifact 7001 fun-windows-amd64.exe "page1-windows"
set_download_artifact 7002 fun-windows-amd64.exe "page2-windows"
set_download_artifact 8001 fun-linux-amd64 "page1-linux"
set_download_artifact 8002 fun-linux-amd64 "page2-linux"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-repo-fallback-pages.log" 2>&1
assert_release_draft v0.1.0 false "multi-page fallback release published"
assert_eq "page2-windows" "$(cat "$(release_assets_dir v0.1.0)/fun-windows-amd64.exe")" "multi-page fallback selects higher numeric id from second page"
assert_eq "page2-linux" "$(cat "$(release_assets_dir v0.1.0)/fun-linux-amd64")" "multi-page fallback selects higher numeric id from second page for linux"
assert_stub_log_contains "api --paginate repos/octo/repo/actions/artifacts?name=v0.1.0-fun-windows-amd64.exe&per_page=100" "multi-page fallback requests paginated windows artifacts"
assert_stub_log_contains "api --paginate repos/octo/repo/actions/artifacts?name=v0.1.0-fun-linux-amd64&per_page=100" "multi-page fallback requests paginated linux artifacts"
assert_stub_log_contains "run download 7002 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "multi-page fallback windows run download flags"
assert_stub_log_contains "run download 8002 --repo octo/repo --name v0.1.0-fun-linux-amd64 --dir " "multi-page fallback linux run download flags"
assert_stub_log_not_contains "run download 7001" "multi-page fallback must not use first-page windows artifact"
assert_stub_log_not_contains "run download 8001" "multi-page fallback must not use first-page linux artifact"
pass "repository artifact fallback parses multi-page paginated responses and selects highest numeric id"

# ---------------------------------------------------------------------------
# finalize: retry rechecks remote main tip before publication (stale retry skips)
# ---------------------------------------------------------------------------
new_repo fin-retry-main-moved-before-finalize
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
assert_eq "1" "$(plan_value count)" "stale retry count"
printf 'later\n' > "$TEST_REPO/later.txt"
git -C "$TEST_REPO" add later.txt
git -C "$TEST_REPO" commit -q -m "fix: later commit"
m="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q origin main
clear_artifacts
clear_local_artifacts "$TEST_REPO"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-main-moved.log" 2>&1
assert_no_release v0.1.0 "stale retry must not create or publish a release"
assert_eq "$m" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "stale retry leaves moved main unchanged"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.1.0)" "stale retry preserves local tag"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "stale retry preserves remote tag"
assert_stub_log_not_contains "releases/tags" "stale retry must not query release-by-tag API"
assert_stub_log_not_contains "releases?per_page=100" "stale retry must not query releases listing either"
assert_stub_log_not_contains "release create" "stale retry must not create a release"
assert_stub_log_not_contains "release upload" "stale retry must not upload assets"
assert_stub_log_not_contains "release edit" "stale retry must not publish a release"
assert_stub_log_not_contains "actions/artifacts" "stale retry must not query repository artifacts"
assert_stub_log_not_contains "actions/runs/" "stale retry must not query run details"
assert_stub_log_not_contains "run download" "stale retry must not download artifacts"
log="$(cat "$TMP_ROOT/fin-retry-main-moved.log")"
assert_contains "$log" "Skipping retry for v0.1.0" "stale retry skip message"
[[ "$log" != *"Release publication failures:"* ]] || fail "stale retry skip must not record a publication failure"
[[ "$log" != *"Unreleased commits:"* ]] || fail "stale retry skip must not list unreleased commits"
pass "retry rechecks remote main tip before publication and skips without creating a release"

# ---------------------------------------------------------------------------
# finalize: retry skips only main push when remote main moves during publication
# ---------------------------------------------------------------------------
new_repo fin-retry-main-moves-during-publication
write_fun_ini "$TEST_REPO" 0.0.0
git -C "$TEST_REPO" add fun.ini
git -C "$TEST_REPO" commit -q -m "base"
a="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q -u origin main
set_pr "$a" "feature/x" 7 "Feature X"
vc="$(create_version_commit "$TEST_REPO" "$a" "0.1.0")"
git -C "$TEST_REPO" push -q origin v0.1.0
run_plan "$TEST_REPO"
retry_releases="$(plan_value releases)"
printf 'later\n' > "$TEST_REPO/later.txt"
git -C "$TEST_REPO" add later.txt
git -C "$TEST_REPO" commit -q -m "fix: later commit"
m="$(git -C "$TEST_REPO" rev-parse HEAD)"
git -C "$TEST_REPO" push -q origin "$m:refs/heads/staging"
clear_artifacts
clear_local_artifacts "$TEST_REPO"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 2, artifacts: [
        {id: 10, name: $win, expired: false, workflow_run: {id: 7110, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 20, name: $linux, expired: false, workflow_run: {id: 8120, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 7110 fun-windows-amd64.exe "race-windows-7110"
set_download_artifact 8120 fun-linux-amd64 "race-linux-8120"
export STUB_GH_AFTER_PUBLISH_GIT_DIR="$TEST_REMOTE"
export STUB_GH_AFTER_PUBLISH_MAIN_SHA="$m"
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry-main-moves-publish.log" 2>&1
unset STUB_GH_AFTER_PUBLISH_GIT_DIR STUB_GH_AFTER_PUBLISH_MAIN_SHA
assert_release_draft v0.1.0 false "release published before main push race"
assert_release_assets v0.1.0 "release published during race has exact four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_eq "$m" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main moved during publication is not overwritten"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.1.0)" "race preserves local tag"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "race preserves remote tag"
log="$(cat "$TMP_ROOT/fin-retry-main-moves-publish.log")"
assert_contains "$log" "Skipping retry main update for v0.1.0: remote main moved during publication" "race main push skipped message"
[[ "$log" != *"Release publication failures:"* ]] || fail "main moving during publication must not fail the run"
[[ "$log" != *"Unreleased commits:"* ]] || fail "main moving during publication must not list unreleased commits"
pass "retry rechecks remote main after publication and skips only main push when main moved"

# ---------------------------------------------------------------------------
# helpers for two-release error-branch tests (later entries continue)
# ---------------------------------------------------------------------------
setup_two_fresh_releases() {
    local name="$1" a_message="${2-feat: A}"
    new_repo "$name"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "base"
    local base
    base="$(git -C "$TEST_REPO" rev-parse HEAD)"
    printf 'a\n' > "$TEST_REPO/a.txt"
    git -C "$TEST_REPO" add a.txt
    if [ -n "$a_message" ]; then
        git -C "$TEST_REPO" commit -q -m "$a_message"
    else
        git -C "$TEST_REPO" commit -q --allow-empty-message -m ""
    fi
    two_a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    printf 'b\n' > "$TEST_REPO/b.txt"
    git -C "$TEST_REPO" add b.txt
    git -C "$TEST_REPO" commit -q -m "fix: B"
    two_b="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$two_a" "feature/a" 1 "Feature A"
    set_pr "$two_b" "fix/b" 2 "Fix B"
    set_event_before "$base"
    run_plan "$TEST_REPO"
    two_releases="$(plan_value releases)"
    set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64" \
        "v0.1.1-fun-windows-amd64.exe" "v0.1.1-fun-linux-amd64"
    make_local_artifacts "$TEST_REPO" 0.1.0
    make_local_artifacts "$TEST_REPO" 0.1.1
}

assert_pub_failure_b_continues() {
    local log_file="$1" a="$2" b="$3" label="$4"
    local log va vb pub_lines
    log="$(cat "$log_file")"
    va="$(local_tag "$TEST_REPO" v0.1.0)"
    [ -n "$va" ] || fail "$label: failed entry A tag must be pushed"
    assert_eq "$va" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "$label: failed entry A tag remains pushed"
    vb="$(local_tag "$TEST_REPO" v0.1.1)"
    [ -n "$vb" ] || fail "$label: later release B not tagged"
    assert_eq "$vb" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "$label: main advances only to later release B version commit"
    assert_release_draft v0.1.1 false "$label: later release B published"
    assert_release_assets v0.1.1 "$label: later release B assets" \
        fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
    assert_contains "$log" "Release publication failures:" "$label: publication failure summary"
    assert_contains "$log" "v0.1.0 $a (release publication failed:" "$label: A publication failure recorded"
    [[ "$log" != *"Unreleased commits:"* ]] || fail "$label: publication failure must not be listed as unreleased commits"
    pub_lines="$(printf '%s\n' "$log" | awk '/^Release publication failures:$/{f=1;next} f && /^  /{print}')"
    [[ "$pub_lines" != *"$b"* ]] || fail "$label: later release B must not be listed as a publication failure"
}

# ---------------------------------------------------------------------------
# finalize: release create failure is a publication failure; later entry continues
# ---------------------------------------------------------------------------
setup_two_fresh_releases fin-create-failure
set_stub_fail create v0.1.0
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-create-failure.log" 2>&1; then
    fail "release create failure must fail publication"
fi
assert_pub_failure_b_continues "$TMP_ROOT/fin-create-failure.log" "$two_a" "$two_b" "create failure"
assert_no_release v0.1.0 "create failure must not leave a draft release"
assert_stub_log_not_contains "release upload v0.1.0" "create failure must not upload A assets"
assert_stub_log_not_contains "release edit v0.1.0" "create failure must not publish A"
assert_contains "$(cat "$TMP_ROOT/fin-create-failure.log")" "failed to create draft release" "create failure reason"
pass "release create failure is a publication failure and later release continues"

# ---------------------------------------------------------------------------
# finalize: release verification API failure after upload; later entry continues
# ---------------------------------------------------------------------------
for verify_mode in network malformed; do
    setup_two_fresh_releases "fin-verify-api-$verify_mode"
    set_verify_error v0.1.0 "$verify_mode"
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-verify-api-$verify_mode.log" 2>&1; then
        fail "release verification API failure $verify_mode must fail publication"
    fi
    assert_pub_failure_b_continues "$TMP_ROOT/fin-verify-api-$verify_mode.log" "$two_a" "$two_b" "verify API failure $verify_mode"
    assert_release_draft v0.1.0 true "verify API failure $verify_mode leaves A draft"
    assert_release_assets v0.1.0 "verify API failure $verify_mode leaves uploaded A assets" \
        fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
    assert_stub_log_not_contains "release edit v0.1.0" "verify API failure $verify_mode must not publish A"
    if [ "$verify_mode" = "network" ]; then
        assert_contains "$(cat "$TMP_ROOT/fin-verify-api-$verify_mode.log")" "failed to verify release assets" "verify API network failure reason"
    else
        assert_contains "$(cat "$TMP_ROOT/fin-verify-api-$verify_mode.log")" "release asset verification failed" "verify API malformed failure reason"
    fi
    assert_stub_log_not_contains "releases/tags" "verify API failure $verify_mode must not call release-by-tag endpoint"
    assert_eq "4" "$(listing_call_count)" "verify API failure $verify_mode: A initial/fresh plus B initial/fresh listing lookups"
    pass "release verification API failure ($verify_mode) is a publication failure and later release continues"
done

# ---------------------------------------------------------------------------
# finalize: invalid listing entry for target tag; later entry continues
# ---------------------------------------------------------------------------
for variant in assets-string assets-entry; do
    setup_two_fresh_releases "fin-invalid-draft-$variant"
    if [ "$variant" = "assets-string" ]; then
        set_lookup_raw_call 1 '[[{"tag_name":"v0.1.0","draft":true,"assets":"bad"}]]'
    else
        set_lookup_raw_call 1 '[[{"tag_name":"v0.1.0","draft":true,"assets":[{"name":123}]}]]'
    fi
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-invalid-draft-$variant.log" 2>&1; then
        fail "invalid listing entry $variant must fail publication"
    fi
    assert_pub_failure_b_continues "$TMP_ROOT/fin-invalid-draft-$variant.log" "$two_a" "$two_b" "invalid listing entry $variant"
    assert_stub_log_not_contains "release create v0.1.0" "invalid listing entry $variant must not create another release"
    assert_stub_log_not_contains "release upload v0.1.0" "invalid listing entry $variant must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "invalid listing entry $variant must not publish"
    assert_stub_log_not_contains "releases/tags" "invalid listing entry $variant must not call release-by-tag endpoint"
    assert_eq "3" "$(listing_call_count)" "invalid listing entry $variant: failed lookup plus later entry initial and fresh lookup"
    assert_contains "$(cat "$TMP_ROOT/fin-invalid-draft-$variant.log")" "release lookup failed" "invalid listing entry $variant reason"
    pass "invalid listing entry ($variant) fails publication and later release continues"
done

setup_single_fresh_release() {
    local name="$1"
    new_repo "$name"
    write_fun_ini "$TEST_REPO" 0.0.0
    git -C "$TEST_REPO" add fun.ini
    git -C "$TEST_REPO" commit -q -m "feat: A"
    single_a="$(git -C "$TEST_REPO" rev-parse HEAD)"
    git -C "$TEST_REPO" push -q -u origin main
    set_pr "$single_a" "feature/a" 1 "Feature A"
    set_event_before "0000000000000000000000000000000000000000"
    run_plan "$TEST_REPO"
    single_releases="$(plan_value releases)"
    set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
    make_local_artifacts "$TEST_REPO" 0.1.0
}

# ---------------------------------------------------------------------------
# stub gh: real GitHub release-by-tag endpoint returns 404 for drafts
# ---------------------------------------------------------------------------
new_repo fin-stub-tags-404
seed_release v0.1.0 true fun-windows-amd64.exe
if gh api repos/octo/repo/releases/tags/v0.1.0 > "$TMP_ROOT/stub-tags-draft.out" 2> "$TMP_ROOT/stub-tags-draft.err"; then
    fail "stub release-by-tag endpoint must return 404 for drafts"
fi
assert_contains "$(cat "$TMP_ROOT/stub-tags-draft.out")" "Not Found" "stub release-by-tag 404 body for drafts"
seed_release v0.2.0 false fun-windows-amd64.exe
gh api repos/octo/repo/releases/tags/v0.2.0 >/dev/null || fail "stub release-by-tag endpoint must return published releases"
pass "stub release-by-tag endpoint returns 404 for drafts and 200 for published releases"

# ---------------------------------------------------------------------------
# finalize: well-formed empty listing ([] and [[]]) means missing -> create draft
# ---------------------------------------------------------------------------
empty_index=0
for empty_fixture in '[]' '[[]]'; do
    empty_index=$((empty_index + 1))
    setup_single_fresh_release "fin-empty-listing-$empty_index"
    set_lookup_raw_call 1 "$empty_fixture"
    : > "$GH_LOG"
    run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-empty-listing-$empty_index.log" 2>&1
    assert_release_draft v0.1.0 false "empty listing $empty_fixture creates and publishes draft"
    assert_release_assets v0.1.0 "empty listing $empty_fixture release assets" \
        fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
    assert_stub_log_contains "release create v0.1.0" "empty listing $empty_fixture creates draft"
    assert_stub_log_contains "release upload v0.1.0" "empty listing $empty_fixture uploads assets"
    assert_stub_log_contains "release edit v0.1.0" "empty listing $empty_fixture publishes draft"
    assert_stub_log_not_contains "releases/tags" "empty listing $empty_fixture must not call release-by-tag endpoint"
    assert_eq "2" "$(listing_call_count)" "empty listing $empty_fixture performs initial and fresh post-upload lookups"
    pass "well-formed empty listing ($empty_fixture) means missing and creates a draft"
done

# ---------------------------------------------------------------------------
# finalize: listing matched by exact tag with other-tag entries ignored
# ---------------------------------------------------------------------------
setup_single_fresh_release fin-listing-other-tag
seed_release v9.9.9 false extra.bin
seed_release v9.9.8 true other.txt extra2.txt
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-listing-other-tag.log" 2>&1
assert_release_draft v0.1.0 false "other-tag listing entries ignored, target draft published"
assert_release_assets v0.1.0 "target release has exact four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_stub_log_contains "release create v0.1.0" "missing target creates draft despite other releases"
assert_stub_log_contains "release upload v0.1.0" "missing target uploads assets"
assert_stub_log_not_contains "releases/tags" "listing lookup must not call release-by-tag endpoint"
assert_eq "2" "$(listing_call_count)" "missing target with other releases performs initial and fresh lookups"
pass "other-tag listing entries are shape-checked only and missing target creates a draft"

# ---------------------------------------------------------------------------
# finalize: near-match tags are not treated as the target tag (exact equality)
# ---------------------------------------------------------------------------
setup_single_fresh_release fin-listing-near-match
seed_release v0.1 false near-prefix.bin
seed_release v0.1.0-extra true near-suffix.bin
seed_release v0.1.00 false near-zero.bin
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-listing-near-match.log" 2>&1
assert_release_draft v0.1.0 false "near-match tags do not match target, draft published"
assert_release_assets v0.1.0 "near-match target release has exact four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_stub_log_contains "release create v0.1.0" "near-match tags treated as missing create draft"
assert_stub_log_contains "release upload v0.1.0" "near-match tags treated as missing upload assets"
assert_stub_log_contains "release edit v0.1.0" "near-match tags treated as missing publish draft"
assert_stub_log_not_contains "releases/tags" "near-match listing lookup must not call release-by-tag endpoint"
assert_eq "2" "$(listing_call_count)" "near-match target performs initial and fresh lookups"
pass "near-match tags (v0.1, v0.1.0-extra, v0.1.00) do not match exact target v0.1.0"

# ---------------------------------------------------------------------------
# finalize: multi-page listing finds draft on a later page
# ---------------------------------------------------------------------------
setup_single_fresh_release fin-listing-multipage-found
seed_release v0.1.0 true \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
set_listing_pages '[[{"tag_name":"v9.9.9","draft":false,"assets":[{"name":"other.bin"}]}],[{"tag_name":"v0.1.0","draft":true,"assets":[{"name":"fun-windows-amd64.exe"},{"name":"fun-windows-amd64.exe.sha256"},{"name":"fun-linux-amd64"},{"name":"fun-linux-amd64.sha256"}]}]]'
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-listing-multipage-found.log" 2>&1
assert_release_draft v0.1.0 false "multi-page later-page draft published"
assert_stub_log_not_contains "release create v0.1.0" "multi-page found draft must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "multi-page complete draft must not upload assets"
assert_stub_log_contains "release edit v0.1.0" "multi-page later-page draft published via edit"
assert_stub_log_not_contains "releases/tags" "multi-page lookup must not call release-by-tag endpoint"
assert_eq "1" "$(listing_call_count)" "multi-page complete draft uses one listing lookup"
pass "multi-page releases listing finds draft on later page and publishes complete draft"

# ---------------------------------------------------------------------------
# finalize: multi-page listing with no matching tag creates draft
# ---------------------------------------------------------------------------
setup_single_fresh_release fin-listing-multipage-missing
set_lookup_raw_call 1 '[[{"tag_name":"v9.9.9","draft":false,"assets":[{"name":"other.bin"}]}],[{"tag_name":"v9.9.8","draft":true,"assets":[]}]]'
: > "$GH_LOG"
run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-listing-multipage-missing.log" 2>&1
assert_release_draft v0.1.0 false "multi-page missing target creates and publishes draft"
assert_release_assets v0.1.0 "multi-page missing target release assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_stub_log_contains "release create v0.1.0" "multi-page missing target creates draft"
assert_stub_log_contains "release upload v0.1.0" "multi-page missing target uploads assets"
assert_stub_log_not_contains "releases/tags" "multi-page missing lookup must not call release-by-tag endpoint"
assert_eq "2" "$(listing_call_count)" "multi-page missing target performs initial and fresh post-upload lookups"
pass "multi-page releases listing with no matching tag creates and publishes a draft"

# ---------------------------------------------------------------------------
# finalize: fresh post-upload listing lookup failure fails publication
# ---------------------------------------------------------------------------
for verify_mode in network malformed zero-byte; do
    setup_single_fresh_release "fin-fresh-lookup-fail-$verify_mode"
    set_verify_error v0.1.0 "$verify_mode"
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-fresh-lookup-fail-$verify_mode.log" 2>&1; then
        fail "fresh post-upload lookup failure $verify_mode must fail publication"
    fi
    v="$(local_tag "$TEST_REPO" v0.1.0)"
    [ -n "$v" ] || fail "fresh lookup failure $verify_mode should keep the pushed tag"
    assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "fresh lookup failure $verify_mode keeps pushed tag"
    assert_eq "$single_a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "fresh lookup failure $verify_mode leaves main unchanged"
    assert_release_draft v0.1.0 true "fresh lookup failure $verify_mode leaves draft unpublished"
    assert_release_assets v0.1.0 "fresh lookup failure $verify_mode leaves uploaded assets" \
        fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
    assert_stub_log_contains "release upload v0.1.0" "fresh lookup failure $verify_mode uploads before verification"
    assert_stub_log_not_contains "release edit v0.1.0" "fresh lookup failure $verify_mode must not publish"
    assert_stub_log_not_contains "releases/tags" "fresh lookup failure $verify_mode must not call release-by-tag endpoint"
    assert_eq "2" "$(listing_call_count)" "fresh lookup failure $verify_mode performs initial and fresh lookup"
    log="$(cat "$TMP_ROOT/fin-fresh-lookup-fail-$verify_mode.log")"
    assert_contains "$log" "v0.1.0 $single_a (release publication failed:" "fresh lookup failure $verify_mode publication summary"
    if [ "$verify_mode" = "network" ]; then
        assert_contains "$log" "failed to verify release assets" "fresh lookup failure $verify_mode reason"
    else
        assert_contains "$log" "release asset verification failed" "fresh lookup failure $verify_mode reason"
    fi
    [[ "$log" != *"Unreleased commits:"* ]] || fail "fresh lookup failure $verify_mode must not be listed as unreleased commits"
    pass "fresh post-upload listing lookup failure ($verify_mode) fails publication and leaves draft"
done

# ---------------------------------------------------------------------------
# finalize: incomplete draft fresh post-upload lookup failure fails publication
# ---------------------------------------------------------------------------
setup_single_fresh_release fin-fresh-lookup-fail-incomplete
seed_release v0.1.0 true fun-windows-amd64.exe
set_verify_error v0.1.0 network
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$single_releases" > "$TMP_ROOT/fin-fresh-lookup-fail-incomplete.log" 2>&1; then
    fail "incomplete draft fresh post-upload lookup failure must fail publication"
fi
assert_eq "$single_a" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "incomplete fresh lookup failure leaves main unchanged"
assert_release_draft v0.1.0 true "incomplete fresh lookup failure leaves draft unpublished"
assert_release_assets v0.1.0 "incomplete fresh lookup failure leaves uploaded four assets" \
    fun-windows-amd64.exe fun-windows-amd64.exe.sha256 fun-linux-amd64 fun-linux-amd64.sha256
assert_stub_log_contains "release upload v0.1.0" "incomplete fresh lookup failure uploads assets"
assert_stub_log_not_contains "release edit v0.1.0" "incomplete fresh lookup failure must not publish"
assert_stub_log_not_contains "releases/tags" "incomplete fresh lookup failure must not call release-by-tag endpoint"
assert_eq "2" "$(listing_call_count)" "incomplete fresh lookup failure performs initial and fresh lookup"
assert_contains "$(cat "$TMP_ROOT/fin-fresh-lookup-fail-incomplete.log")" "failed to verify release assets" \
    "incomplete fresh lookup failure reason"
pass "incomplete draft fresh post-upload lookup failure fails publication and leaves draft"

# ---------------------------------------------------------------------------
# finalize: fail-closed lookup errors are publication failures; later entries continue
# ---------------------------------------------------------------------------
for scenario in network malformed zero-byte non-array invalid-entry duplicate; do
    setup_two_fresh_releases "fin-lookup-continue-$scenario"
    case "$scenario" in
        network) set_lookup_error_call 1 network ;;
        malformed) set_lookup_raw_call 1 '{not valid json' ;;
        zero-byte) set_lookup_raw_call 1 '' ;;
        non-array) set_lookup_raw_call 1 '{"message":"not an array"}' ;;
        invalid-entry) set_lookup_raw_call 1 '[[{"tag_name":"v0.1.0","draft":true,"assets":[{"name":123}]}]]' ;;
        duplicate) set_lookup_raw_call 1 '[[{"tag_name":"v0.1.0","draft":true,"assets":[]},{"tag_name":"v0.1.0","draft":false,"assets":[]}]]' ;;
    esac
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-lookup-continue-$scenario.log" 2>&1; then
        fail "fail-closed lookup $scenario must fail finalize"
    fi
    assert_pub_failure_b_continues "$TMP_ROOT/fin-lookup-continue-$scenario.log" "$two_a" "$two_b" "fail-closed lookup $scenario"
    assert_no_release v0.1.0 "fail-closed lookup $scenario must not create A release"
    assert_stub_log_not_contains "release create v0.1.0" "fail-closed lookup $scenario must not create a release"
    assert_stub_log_not_contains "release upload v0.1.0" "fail-closed lookup $scenario must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "fail-closed lookup $scenario must not publish"
    assert_stub_log_not_contains "releases/tags" "fail-closed lookup $scenario must not call release-by-tag endpoint"
    assert_eq "3" "$(listing_call_count)" "fail-closed lookup $scenario: failed A lookup plus B initial and fresh lookups"
    assert_contains "$(cat "$TMP_ROOT/fin-lookup-continue-$scenario.log")" "release lookup failed" "fail-closed lookup $scenario reason"
    pass "fail-closed release lookup ($scenario) fails publication and later entries continue"
done

# ---------------------------------------------------------------------------
# finalize: downloaded repository artifact missing asset file; later entry continues
# ---------------------------------------------------------------------------
setup_two_fresh_releases fin-download-missing-asset
rm -rf "$TEST_REPO/artifacts/v0.1.0-fun-windows-amd64.exe" "$TEST_REPO/artifacts/v0.1.0-fun-linux-amd64"
set_repo_artifacts "$(jq -cn \
    --arg win "v0.1.0-fun-windows-amd64.exe" \
    --arg linux "v0.1.0-fun-linux-amd64" '
    {total_count: 2, artifacts: [
        {id: 100, name: $win, expired: false, workflow_run: {id: 6100, head_branch: "main", repository_id: 1, head_repository_id: 1}},
        {id: 200, name: $linux, expired: false, workflow_run: {id: 6200, head_branch: "main", repository_id: 1, head_repository_id: 1}}
    ]}')"
set_download_artifact 6100 fun-windows-amd64.exe "should-not-stage-windows"
set_drop_download "v0.1.0-fun-windows-amd64.exe" yes
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-download-missing-asset.log" 2>&1; then
    fail "downloaded artifact missing asset must fail publication"
fi
assert_pub_failure_b_continues "$TMP_ROOT/fin-download-missing-asset.log" "$two_a" "$two_b" "downloaded artifact missing asset"
assert_no_release v0.1.0 "downloaded artifact missing asset must not create A release"
assert_stub_log_contains "api repos/octo/repo/actions/runs/6100" "downloaded artifact missing asset verifies run 6100"
assert_stub_log_contains "run download 6100 --repo octo/repo --name v0.1.0-fun-windows-amd64.exe --dir " "downloaded artifact missing asset attempts download"
assert_stub_log_not_contains "release create v0.1.0" "downloaded artifact missing asset must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "downloaded artifact missing asset must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "downloaded artifact missing asset must not publish"
assert_contains "$(cat "$TMP_ROOT/fin-download-missing-asset.log")" "is missing fun-windows-amd64.exe" "downloaded artifact missing asset reason"
pass "downloaded repository artifact missing asset fails publication and later release continues"

# ---------------------------------------------------------------------------
# finalize: incomplete PR metadata fails publication; later entry continues
# ---------------------------------------------------------------------------
for variant in title-null url-empty; do
    setup_two_fresh_releases "fin-incomplete-pr-$variant"
    if [ "$variant" = "title-null" ]; then
        two_releases="$(printf '%s' "$two_releases" | jq -c '.[0].pr_title = null')"
    else
        two_releases="$(printf '%s' "$two_releases" | jq -c '.[0].pr_url = ""')"
    fi
    : > "$GH_LOG"
    if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-incomplete-pr-$variant.log" 2>&1; then
        fail "incomplete PR metadata $variant must fail publication"
    fi
    assert_pub_failure_b_continues "$TMP_ROOT/fin-incomplete-pr-$variant.log" "$two_a" "$two_b" "incomplete PR metadata $variant"
    assert_no_release v0.1.0 "incomplete PR metadata $variant must not create A release"
    assert_stub_log_not_contains "release create v0.1.0" "incomplete PR metadata $variant must not create a release"
    assert_stub_log_not_contains "release upload v0.1.0" "incomplete PR metadata $variant must not upload assets"
    assert_stub_log_not_contains "release edit v0.1.0" "incomplete PR metadata $variant must not publish"
    assert_contains "$(cat "$TMP_ROOT/fin-incomplete-pr-$variant.log")" "incomplete pull request metadata" "incomplete PR metadata $variant reason"
    pass "incomplete PR metadata ($variant) fails publication and later release continues"
done

# ---------------------------------------------------------------------------
# finalize: empty commit subject notes failure; later entry continues
# ---------------------------------------------------------------------------
setup_two_fresh_releases fin-notes-subject-failure ""
two_releases="$(printf '%s' "$two_releases" | jq -c '.[0] += {branch: "", pr_number: null, pr_title: null, pr_url: null}')"
: > "$GH_LOG"
if run_finalize "$TEST_REPO" "$two_releases" > "$TMP_ROOT/fin-notes-subject-failure.log" 2>&1; then
    fail "empty commit subject notes failure must fail publication"
fi
assert_pub_failure_b_continues "$TMP_ROOT/fin-notes-subject-failure.log" "$two_a" "$two_b" "empty commit subject notes failure"
assert_no_release v0.1.0 "empty commit subject notes failure must not create A release"
assert_stub_log_not_contains "release create v0.1.0" "empty commit subject notes failure must not create a release"
assert_stub_log_not_contains "release upload v0.1.0" "empty commit subject notes failure must not upload assets"
assert_stub_log_not_contains "release edit v0.1.0" "empty commit subject notes failure must not publish"
assert_contains "$(cat "$TMP_ROOT/fin-notes-subject-failure.log")" "empty released commit subject" "empty commit subject notes failure reason"
pass "empty released commit subject notes failure is a publication failure and later release continues"

# ---------------------------------------------------------------------------
# check-release-workflow.sh: YAML mapping bypasses (whitespace, explicit keys,
# anchors/tags, multi-word keys, lone-CR line smuggling) cannot bypass assertions
# ---------------------------------------------------------------------------
WORKFLOW_FILE="$(cd "$SCRIPTS_DIR/../.." && pwd)/.github/workflows/release.yml"
[ -f "$WORKFLOW_FILE" ] || fail "validator test fixture workflow missing: $WORKFLOW_FILE"
tr -d '\r' < "$WORKFLOW_FILE" > "$TMP_ROOT/wf-baseline.yml"
awk 'BEGIN { crlf = sprintf("%c%c", 13, 10) } { printf "%s%s", $0, crlf }' \
    "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-baseline-crlf.yml"
for baseline in "$WORKFLOW_FILE" "$TMP_ROOT/wf-baseline.yml" "$TMP_ROOT/wf-baseline-crlf.yml"; do
    if ! bash "$SCRIPTS_DIR/check-release-workflow.sh" "$baseline" >/dev/null 2>&1; then
        fail "validator baseline workflow must pass: $baseline"
    fi
done
make_workflow_mutant() {
    local out="$1" marker="$2" insert="$3"
    printf '%b\n' "$insert" > "$TMP_ROOT/wf-insert.txt"
    awk -v marker="$marker" -v insert_file="$TMP_ROOT/wf-insert.txt" '
        { print }
        $0 == marker {
            while ((getline line < insert_file) > 0) print line
            close(insert_file)
        }
    ' "$TMP_ROOT/wf-baseline.yml" > "$out"
}
with_path_marker="          path: artifacts"
plan_test_marker="        run: bash .github/scripts/test-release-scripts.sh"
make_workflow_mutant "$TMP_ROOT/wf-whitespace-with.yml" "$with_path_marker" '          merge-multiple : false'
make_workflow_mutant "$TMP_ROOT/wf-whitespace-env.yml" "$with_path_marker" '        env : {EVIL: "1"}'
awk 'BEGIN { done = 0 } { if (!done && $0 == "    runs-on: ubuntu-latest") { print "    runs-on : ubuntu-latest"; done = 1 } else { print } }' \
    "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-whitespace-runs-on.yml"
make_workflow_mutant "$TMP_ROOT/wf-explicit-env.yml" "$with_path_marker" '        ? env\n        : {EVIL: "1"}'
make_workflow_mutant "$TMP_ROOT/wf-anchor-env.yml" "$with_path_marker" '        &a env : {EVIL: "1"}'
make_workflow_mutant "$TMP_ROOT/wf-tag-env.yml" "$with_path_marker" '        !!str "env" : {EVIL: "1"}'
make_workflow_mutant "$TMP_ROOT/wf-anchor-with-key.yml" "$with_path_marker" '          &a merge-multiple : false'
make_workflow_mutant "$TMP_ROOT/wf-explicit-with-key.yml" "$with_path_marker" '          ? merge-multiple\n          : false'
make_workflow_mutant "$TMP_ROOT/wf-multiword-key.yml" "$with_path_marker" '          extra key : value'
make_workflow_mutant "$TMP_ROOT/wf-cr-with-key.yml" "$with_path_marker" '        #x\r          merge-multiple: false'
make_workflow_mutant "$TMP_ROOT/wf-cr-continue-on-error.yml" "$plan_test_marker" '        #c\r        continue-on-error: true'
make_workflow_mutant "$TMP_ROOT/wf-explicit-continue-on-error.yml" "$plan_test_marker" '        ? continue-on-error\n        : true'
mutants=(
    wf-whitespace-with.yml
    wf-whitespace-env.yml
    wf-whitespace-runs-on.yml
    wf-explicit-env.yml
    wf-anchor-env.yml
    wf-tag-env.yml
    wf-anchor-with-key.yml
    wf-explicit-with-key.yml
    wf-multiword-key.yml
    wf-cr-with-key.yml
    wf-cr-continue-on-error.yml
    wf-explicit-continue-on-error.yml
)
for mutant in "${mutants[@]}"; do
    if bash "$SCRIPTS_DIR/check-release-workflow.sh" "$TMP_ROOT/$mutant" >/dev/null 2>&1; then
        fail "validator must reject YAML bypass mutant $mutant"
    fi
done
pass "validator rejects YAML mapping bypasses (whitespace, explicit keys, anchors/tags, multi-word keys, lone-CR smuggling)"

# ---------------------------------------------------------------------------
# check-release-workflow.sh: deploy-key ssh-key input must be exactly the
# RELEASE_DEPLOY_KEY on the finalize checkout and nowhere else
# ---------------------------------------------------------------------------
awk '$0 != "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}" { print }' \
    "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-missing-ssh-key.yml"
awk '
    {
        line = $0
        if (line == "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}") {
            line = "          ssh-key: ${{ secrets.OTHER_DEPLOY_KEY }}"
        }
        print line
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-wrong-ssh-key.yml"
awk '
    { print }
    $0 == "          fetch-tags: true" && ++seen == 1 {
        print "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}"
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-plan-ssh-key.yml"
awk '
    { print }
    $0 == "          ref: ${{ matrix.commit }}" {
        print "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}"
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-build-ssh-key.yml"
awk '
    { print }
    $0 == "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}" {
        print "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}"
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-duplicate-ssh-key.yml"
awk '
    { print }
    $0 == "          ssh-key: ${{ secrets.RELEASE_DEPLOY_KEY }}" {
        print "          token: ${{ secrets.GITHUB_TOKEN }}"
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-extra-finalize-with.yml"
ssh_key_mutants=(
    wf-missing-ssh-key.yml
    wf-wrong-ssh-key.yml
    wf-plan-ssh-key.yml
    wf-build-ssh-key.yml
    wf-duplicate-ssh-key.yml
    wf-extra-finalize-with.yml
)
for mutant in "${ssh_key_mutants[@]}"; do
    if bash "$SCRIPTS_DIR/check-release-workflow.sh" "$TMP_ROOT/$mutant" >/dev/null 2>&1; then
        fail "validator must reject ssh-key mutant $mutant"
    fi
done
pass "validator rejects missing, wrong, misplaced, duplicate and extra deploy-key ssh-key inputs"

# ---------------------------------------------------------------------------
# check-release-workflow.sh: bootstrap ordering, sibling provisioning and
# Windows save/restore coverage (binary + tracked build script)
# ---------------------------------------------------------------------------
remove_workflow_step() {
    local out="$1" name="$2"
    awk -v name="$name" '
        BEGIN { target = "      - name: " name; skip = 0 }
        $0 == target { skip = 1; next }
        skip && /^      - / { skip = 0 }
        skip { next }
        { print }
    ' "$TMP_ROOT/wf-baseline.yml" > "$out"
}
remove_workflow_step "$TMP_ROOT/wf-missing-bootstrap-win.yml" "Bootstrap dependencies (Windows)"
remove_workflow_step "$TMP_ROOT/wf-missing-bootstrap-linux.yml" "Bootstrap dependencies (Linux)"
awk '
    BEGIN { saved = ""; want = 0; moved = 0 }
    $0 == "      - name: Bootstrap dependencies (Linux)" { saved = $0 "\n"; want = 2; next }
    want > 0 { saved = saved $0 "\n"; want--; next }
    $0 == "        run: bash .github/scripts/set-fun-ini-version.sh fun.ini \"${{ matrix.version }}\"" {
        print
        printf "%s", saved
        moved = 1
        next
    }
    { print }
    END { if (!moved) exit 1 }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-bootstrap-misordered.yml"
awk '
    {
        if ($0 == "      - name: Smoke test (Windows)") {
            print "      - name: Provision Windows smoke-test prerequisites"
            print "        if: runner.os == '\''Windows'\''"
            print "        shell: pwsh"
            print "        run: Copy-Item -Path vendor/fundamental -Destination ../fundamental -Recurse"
        }
        print
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-reprovision.yml"
awk '
    {
        if ($0 == "      - name: Save Windows build output") {
            print
            getline
            print
            print "        run: Copy-Item -Path vendor/fundamental -Destination ../fundamental -Recurse"
            next
        }
        print
    }
' "$TMP_ROOT/wf-baseline.yml" > "$TMP_ROOT/wf-sibling-copy.yml"

save_run='        run: Copy-Item -Path build/fun-windows-amd64.exe -Destination "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Force; Copy-Item -Path build-windows-amd64.bat -Destination "$env:RUNNER_TEMP/build-windows-amd64.bat" -Force'
restore_run='        run: Copy-Item -Path "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Destination build/fun-windows-amd64.exe -Force; Copy-Item -Path "$env:RUNNER_TEMP/build-windows-amd64.bat" -Destination build-windows-amd64.bat -Force'
save_no_script='        run: Copy-Item -Path build/fun-windows-amd64.exe -Destination "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Force'
save_no_binary='        run: Copy-Item -Path build-windows-amd64.bat -Destination "$env:RUNNER_TEMP/build-windows-amd64.bat" -Force'
restore_no_script='        run: Copy-Item -Path "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Destination build/fun-windows-amd64.exe -Force'
restore_no_binary='        run: Copy-Item -Path "$env:RUNNER_TEMP/build-windows-amd64.bat" -Destination build-windows-amd64.bat -Force'
replace_workflow_line() {
    local out="$1" old="$2" new="$3"
    awk -v old="$old" -v new="$new" '
        BEGIN { replaced = 0 }
        $0 == old { print new; replaced = 1; next }
        { print }
        END { if (!replaced) exit 1 }
    ' "$TMP_ROOT/wf-baseline.yml" > "$out"
}
replace_workflow_line "$TMP_ROOT/wf-save-no-script.yml" "$save_run" "$save_no_script"
replace_workflow_line "$TMP_ROOT/wf-save-no-binary.yml" "$save_run" "$save_no_binary"
replace_workflow_line "$TMP_ROOT/wf-restore-no-script.yml" "$restore_run" "$restore_no_script"
replace_workflow_line "$TMP_ROOT/wf-restore-no-binary.yml" "$restore_run" "$restore_no_binary"

bootstrap_mutants=(
    wf-missing-bootstrap-win.yml
    wf-missing-bootstrap-linux.yml
    wf-bootstrap-misordered.yml
    wf-reprovision.yml
    wf-sibling-copy.yml
    wf-save-no-script.yml
    wf-save-no-binary.yml
    wf-restore-no-script.yml
    wf-restore-no-binary.yml
)
for mutant in "${bootstrap_mutants[@]}"; do
    if bash "$SCRIPTS_DIR/check-release-workflow.sh" "$TMP_ROOT/$mutant" >/dev/null 2>&1; then
        fail "validator must reject bootstrap/save-restore mutant $mutant"
    fi
done
pass "validator rejects missing/misordered bootstrap, re-added sibling provisioning and incomplete save/restore"

# ---------------------------------------------------------------------------
# Bootstrap fixture tests (local loopback HTTP server)
# ---------------------------------------------------------------------------
if ! bash "$SCRIPTS_DIR/test-bootstrap-fun.sh" > "$TMP_ROOT/bootstrap-fixtures.log" 2>&1; then
    cat "$TMP_ROOT/bootstrap-fixtures.log" >&2
    fail "bootstrap fixture tests failed"
fi
pass "bootstrap fixture tests passed"

echo "========================================"
echo "Release script tests passed: $PASS_COUNT"
echo "========================================"
