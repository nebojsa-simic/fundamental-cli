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
[ "${1:-}" = "api" ] || { echo "stub gh: unsupported command" >&2; exit 1; }
shift
jq_expr=""
endpoint=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --paginate) shift ;;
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
elif [[ "$endpoint" =~ ^repos/[^/]+/[^/]+/actions/runs/[^/]+/artifacts$ ]]; then
    if [ -n "${STUB_GH_ARTIFACTS_FILE:-}" ] && [ -f "$STUB_GH_ARTIFACTS_FILE" ]; then
        response="$(cat "$STUB_GH_ARTIFACTS_FILE")"
    else
        response='{"total_count":0,"artifacts":[]}'
    fi
else
    echo "stub gh: unsupported endpoint $endpoint" >&2
    exit 1
fi
if [ -n "$jq_expr" ]; then
    printf '%s' "$response" | jq -r "$jq_expr"
else
    printf '%s' "$response"
fi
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
    local repo="$1" releases="$2" run_id="${3:-555}"
    (
        cd "$repo"
        RELEASES="$releases" \
        GITHUB_REPOSITORY="octo/repo" \
        GITHUB_RUN_ID="$run_id" \
        PATH="$BIN_DIR:$PATH" \
        bash "$SCRIPTS_DIR/release-finalize.sh"
    )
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
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-basic.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "fresh finalize did not create tag"
assert_eq "Release v0.1.0 [skip release]" "$(git -C "$TEST_REPO" log -1 --format=%s "$v")" "version commit subject"
assert_eq "$a" "$(git -C "$TEST_REPO" log -1 --format=%P "$v")" "version commit parent"
assert_eq "fun.ini" "$(git -C "$TEST_REPO" diff-tree --no-commit-id --name-only -r "$v")" "version commit touches only fun.ini"
assert_contains "$(git -C "$TEST_REPO" show "$v:fun.ini")" "version = 0.1.0" "tagged fun.ini version"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "remote main advanced"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "tag pushed"
# Matching existing tag reuse with artifacts absent retries main.
git --git-dir "$TEST_REMOTE" update-ref refs/heads/main "$a"
clear_artifacts
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-basic-reuse.log" 2>&1
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "matching tag reuse retries main"
assert_eq "$v" "$(local_tag "$TEST_REPO" v0.1.0)" "matching tag unchanged"
pass "finalize creates version commit/tag, updates main and reuses matching tag without artifacts"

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
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-empty-diff.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "empty-diff finalize did not create tag"
assert_eq "$a" "$(git -C "$TEST_REPO" log -1 --format=%P "$v")" "empty-diff version commit parent"
assert_eq "Release v0.1.0 [skip release]" "$(git -C "$TEST_REPO" log -1 --format=%s "$v")" "empty-diff version commit subject"
assert_eq "" "$(git -C "$TEST_REPO" diff-tree --no-commit-id --name-only -r "$v")" "empty-diff version commit has empty diff"
assert_eq "$(git -C "$TEST_REPO" rev-parse "${a}^{tree}")" "$(git -C "$TEST_REPO" rev-parse "${v}^{tree}")" "empty-diff tag tree equals released tree"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "empty-diff first finalize advances main"
before_count="$(git -C "$TEST_REPO" rev-list --all --count)"
clear_artifacts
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
set_artifacts "v0.1.0-fun-windows-amd64.exe" "v0.1.0-fun-linux-amd64"
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-missing-rerun.log" 2>&1
v="$(local_tag "$TEST_REPO" v0.1.0)"
[ -n "$v" ] || fail "rerun with both artifacts must create tag"
assert_eq "$v" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "rerun advances main"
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
run_finalize "$TEST_REPO" "$retry_releases" > "$TMP_ROOT/fin-retry.log" 2>&1
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "retry-only finalize advances main without artifacts"
pass "retry-only finalize pushes genuine existing version commit without artifacts"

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
if run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-broken.log" 2>&1; then
    fail "broken middle commit must fail finalize"
fi
va="$(local_tag "$TEST_REPO" v0.1.0)"
vc="$(local_tag "$TEST_REPO" v0.2.0)"
[ -n "$va" ] && [ -n "$vc" ] || fail "A and C must be tagged"
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.1)" "B must not be tagged"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "main ends at C version commit"
assert_contains "$(cat "$TMP_ROOT/fin-broken.log")" "$b" "broken commit named unreleased"
clear_artifacts
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-broken-stale.log" 2>&1
assert_eq "" "$(local_tag "$TEST_REPO" v0.1.1)" "stale rerun leaves B untagged"
assert_eq "$va" "$(local_tag "$TEST_REPO" v0.1.0)" "stale rerun preserves A tag"
assert_eq "$vc" "$(local_tag "$TEST_REPO" v0.2.0)" "stale rerun preserves C tag"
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
run_finalize "$TEST_REPO" "$releases" > "$TMP_ROOT/fin-multi.log" 2>&1
va="$(local_tag "$TEST_REPO" v0.1.0)"
vb="$(local_tag "$TEST_REPO" v0.1.1)"
vc="$(local_tag "$TEST_REPO" v0.2.0)"
[ -n "$va" ] && [ -n "$vb" ] && [ -n "$vc" ] || fail "multi release must create all tags"
assert_eq "$vc" "$(remote_ref "$TEST_REMOTE" refs/heads/main)" "only newest version commit on main"
assert_eq "$va" "$(remote_ref "$TEST_REMOTE" refs/tags/v0.1.0)" "earlier tag pushed"
pass "multi-release finalize pushes only newest version commit to main"

echo "========================================"
echo "Release script tests passed: $PASS_COUNT"
echo "========================================"
