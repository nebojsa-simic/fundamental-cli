#!/usr/bin/env bash
# Validate the release workflow invariants: orchestration shape, least-privilege
# permissions, concurrency, dynamic build matrix, version rewrite ordering,
# build/smoke/upload gating and absence of publication/force-push tokens.
# Self-contained: uses only bash, grep, sed and awk available on GitHub runners.
set -euo pipefail

workflow="${1:-.github/workflows/release.yml}"
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

[ -f "$workflow" ] || fail "workflow not found: $workflow"

# Trim surrounding whitespace and one layer of matching quotes from a scalar.
normalize_scalar() {
    local s="$1"
    s="$(printf '%s' "$s" | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//')"
    if [ "${s:0:1}" = '"' ] && [ "${s: -1}" = '"' ]; then
        s="${s:1:${#s}-2}"
    elif [ "${s:0:1}" = "'" ] && [ "${s: -1}" = "'" ]; then
        s="${s:1:${#s}-2}"
    fi
    printf '%s' "$s" | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//'
}

# Validate structure without comments (full-line and trailing YAML comments).
# Normalize CR to LF first so lone-CR line breaks (YAML line breaks) split
# lines instead of letting later content hide inside a comment.
tr '\r' '\n' < "$workflow" \
    | sed -E -e '/^[[:space:]]*#/d' -e 's/[[:space:]]+#.*$//' \
    | sed '/^[[:space:]]*$/d' > "$tmpdir/wf"
wf="$tmpdir/wf"

# Reject quoted YAML mapping keys at any indentation/list-item position so quoted
# keys cannot bypass the unquoted allow-list and failure-gating checks below.
quoted_key_line="$(awk '
BEGIN { sq = sprintf("%c", 39) }
{
    line = $0
    sub(/^[[:space:]]+/, "", line)
    sub(/^-[[:space:]]+/, "", line)
    if (line ~ /^"[^"]*"[[:space:]]*:/) { print $0; exit }
    if (index(line, sq) == 1) {
        rest = substr(line, 2)
        while (match(rest, sq)) {
            after = substr(rest, RSTART + 1)
            if (after ~ /^[[:space:]]*:/) { print $0; exit }
            rest = after
        }
    }
}
' "$wf")"
[ -z "$quoted_key_line" ] || fail "quoted YAML mapping keys are not allowed: $quoted_key_line"

# Reject unquoted YAML mapping keys with whitespace before the colon
# (runs-on : ubuntu-latest, merge-multiple : false, env : {...}) so valid YAML
# cannot bypass the key allow-lists and nested-key/env assertions below.
whitespace_key_line="$(awk '
{
    line = $0
    sub(/^[[:space:]]+/, "", line)
    sub(/^-[[:space:]]+/, "", line)
    if (line ~ /^[A-Za-z_][A-Za-z0-9_.-]*[[:space:]]+:/) { print $0; exit }
}
' "$wf")"
[ -z "$whitespace_key_line" ] || fail "YAML mapping keys must not contain whitespace before ':': $whitespace_key_line"

# Reject YAML node properties/aliases/tags, explicit key/value indicators and
# multi-word/non-standard mapping keys so valid YAML forms cannot bypass the
# key allow-lists and nested assertions below. Multi-line block scalar contents
# (e.g. run: |) are skipped by indentation.
invalid_mapping_line="$(awk '
function indent_of(s) {
    match(s, /^[[:space:]]*/)
    return RLENGTH
}
BEGIN { block_indent = -1 }
{
    raw = $0
    if (block_indent >= 0) {
        if (raw ~ /^[[:space:]]*$/) next
        if (indent_of(raw) > block_indent) next
        block_indent = -1
    }
    line = raw
    sub(/^[[:space:]]+/, "", line)
    if (line ~ /^-[[:space:]]+/) {
        sub(/^-[[:space:]]+/, "", line)
    }
    if (line ~ /^[&*!]/ || line ~ /^\?([[:space:]]|$)/ || line ~ /^:([[:space:]]|$)/) {
        print raw
        exit
    }
    colon = index(line, ":")
    if (colon == 0) {
        print raw
        exit
    }
    prefix = substr(line, 1, colon - 1)
    if (prefix !~ /^[A-Za-z_][A-Za-z0-9_-]*$/) {
        print raw
        exit
    }
    rest = substr(line, colon + 1)
    if (rest ~ /^[[:space:]]*[|>][0-9]*[+-]?[[:space:]]*$/) {
        block_indent = indent_of(raw)
    }
}
' "$wf")"
[ -z "$invalid_mapping_line" ] || fail "unsupported or malformed YAML mapping line: $invalid_mapping_line"

# Top-level shape: name, on, permissions, concurrency, jobs only.
unexpected_top_line="$(awk '/^[^[:space:]]/ && $0 !~ /^(name|on|permissions|concurrency|jobs)[[:space:]]*:/ { print; exit }' "$wf")"
[ -z "$unexpected_top_line" ] || fail "unexpected top-level content: $unexpected_top_line"
top_keys="$(awk -F: '/^[A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { k=$1; gsub(/[[:space:]]+$/, "", k); printf "%s ", k }' "$wf")"
[ "$top_keys" = "name on permissions concurrency jobs " ] || fail "unexpected top-level keys: $top_keys (expected name on permissions concurrency jobs)"
name_value="$(sed -n -E 's/^name[[:space:]]*:[[:space:]]*//p' "$wf")"
[ "$(printf '%s\n' "$name_value" | grep -c . || true)" -eq 1 ] || fail "expected top-level 'name: Release'"
[ "$(normalize_scalar "$name_value")" = "Release" ] || fail "expected top-level 'name: Release'"

# Triggers: push and pull_request targeting main only (quoting/whitespace tolerant).
on_block="$(awk '/^on[[:space:]]*:/{f=1;next} f && /^[^[:space:]]/{exit} f' "$wf")"
seen_push=0
seen_pull_request=0
branch_push=0
branch_pull_request=0
current_trigger=""
trigger_indent=""
while IFS= read -r raw_line; do
    line="${raw_line#"${raw_line%%[![:space:]]*}"}"
    line="${line%"${line##*[![:space:]]}"}"
    [ -n "$line" ] || continue
    leading="${raw_line%%[![:space:]]*}"
    indent="${#leading}"
    [ -n "$trigger_indent" ] || trigger_indent="$indent"
    case "$line" in
        *:*) ;;
        *) fail "workflow must trigger only on push/pull_request to branches [main]" ;;
    esac
    key="$(normalize_scalar "${line%%:*}")"
    val="$(normalize_scalar "${line#*:}")"
    if [ "$indent" -eq "$trigger_indent" ]; then
        [ -z "$val" ] || fail "workflow must trigger only on push/pull_request to branches [main]"
        case "$key" in
            push)
                [ "$seen_push" -eq 0 ] || fail "workflow must trigger only on push/pull_request to branches [main]"
                seen_push=1
                ;;
            pull_request)
                [ "$seen_pull_request" -eq 0 ] || fail "workflow must trigger only on push/pull_request to branches [main]"
                seen_pull_request=1
                ;;
            *) fail "workflow must trigger only on push/pull_request to branches [main]" ;;
        esac
        current_trigger="$key"
    elif [ "$indent" -gt "$trigger_indent" ]; then
        [ -n "$current_trigger" ] || fail "workflow must trigger only on push/pull_request to branches [main]"
        [ "$key" = "branches" ] || fail "workflow must trigger only on push/pull_request to branches [main]"
        case "$val" in
            \[*\]) ;;
            *) fail "workflow must trigger only on push/pull_request to branches [main]" ;;
        esac
        inner="${val#\[}"
        inner="${inner%\]}"
        inner="$(normalize_scalar "$inner")"
        case "$inner" in
            *,*) fail "workflow must trigger only on push/pull_request to branches [main]" ;;
        esac
        [ "$inner" = "main" ] || fail "workflow must trigger only on push/pull_request to branches [main]"
        if [ "$current_trigger" = "push" ]; then
            [ "$branch_push" -eq 0 ] || fail "workflow must trigger only on push/pull_request to branches [main]"
            branch_push=1
        else
            [ "$branch_pull_request" -eq 0 ] || fail "workflow must trigger only on push/pull_request to branches [main]"
            branch_pull_request=1
        fi
    else
        fail "workflow must trigger only on push/pull_request to branches [main]"
    fi
done <<< "$on_block"
[ "$seen_push" -eq 1 ] && [ "$seen_pull_request" -eq 1 ] \
    && [ "$branch_push" -eq 1 ] && [ "$branch_pull_request" -eq 1 ] \
    || fail "workflow must trigger only on push/pull_request to branches [main]"

# Least privilege: top-level read-only permissions (quoting/whitespace tolerant).
perm_block="$(awk '/^permissions[[:space:]]*:/{f=1;next} f && /^[^[:space:]]/{exit} f' "$wf")"
perm_lines="$(printf '%s\n' "$perm_block" | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//' | grep . || true)"
[ "$(printf '%s\n' "$perm_lines" | grep -c . || true)" -eq 1 ] || fail "expected top-level 'permissions: contents: read'"
case "$perm_lines" in
    *:*) ;;
    *) fail "expected top-level 'permissions: contents: read'" ;;
esac
[ "$(normalize_scalar "${perm_lines%%:*}")" = "contents" ] || fail "expected top-level 'permissions: contents: read'"
[ "$(normalize_scalar "${perm_lines#*:}")" = "read" ] || fail "expected top-level 'permissions: contents: read'"

block_trimmed() {
    sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//' | grep . || true
}

# Top-level concurrency: serializes runs without canceling an in-progress release.
concurrency_block="$(awk '/^concurrency[[:space:]]*:/{f=1;next} f && /^[^[:space:]]/{exit} f' "$wf")"
expected_concurrency="$(cat <<'EOF'
group: release-${{ github.ref }}
cancel-in-progress: false
EOF
)"
[ -n "$concurrency_block" ] || fail "missing top-level concurrency block"
[ "$(printf '%s\n' "$concurrency_block" | block_trimmed)" = "$expected_concurrency" ] \
    || fail "expected top-level concurrency group release-\${{ github.ref }} with cancel-in-progress: false"

# Jobs: exactly plan, build, finalize in that order.
jobs_block="$(awk '/^jobs[[:space:]]*:/{f=1;next} f' "$wf")"
bad_jobs_line="$(printf '%s\n' "$jobs_block" | awk '$0 !~ /^  (plan|build|finalize):$/ && $0 !~ /^    / { print; exit }')"
[ -z "$bad_jobs_line" ] || fail "unexpected content in jobs: $bad_jobs_line"
job_names="$(printf '%s\n' "$jobs_block" | awk '/^  [A-Za-z_][A-Za-z0-9_-]*:$/ { line=$0; sub(/^  /, "", line); sub(/:$/, "", line); printf "%s ", line }')"
[ "$job_names" = "plan build finalize " ] || fail "expected jobs plan, build, finalize, got: $job_names"

job_block() {
    printf '%s\n' "$jobs_block" | awk -v job="$1" '$0 == "  " job ":" { f=1; next } f && /^  [^[:space:]]/ { exit } f'
}

job_key_value() {
    local job="$1" key="$2"
    job_block "$job" | sed -n "s/^    $key:[[:space:]]*//p" | head -n 1
}

job_key_value_norm() {
    normalize_scalar "$(job_key_value "$1" "$2")"
}

validate_job_keys() {
    local job="$1" allowed="$2" required="$3"
    local block bad unexpected key_list seen_keys job_key req
    block="$(job_block "$job")"
    bad="$(printf '%s\n' "$block" | awk '!/^    /{ print; exit }')"
    [ -z "$bad" ] || fail "unexpected job-level content under $job: $bad"
    unexpected="$(printf '%s\n' "$block" | awk '/^    [^[:space:]]/ && $0 !~ /^    [A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { print; exit }')"
    [ -z "$unexpected" ] || fail "unexpected job-level content under $job: $unexpected"
    key_list="$(printf '%s\n' "$block" | awk '/^    [A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { line=$0; sub(/^    /, "", line); sub(/[[:space:]]*:.*/, "", line); print line }')"
    seen_keys=" "
    while IFS= read -r job_key; do
        [ -n "$job_key" ] || continue
        case " $allowed " in
            *" $job_key "*) ;;
            *) fail "unexpected job-level key under $job: $job_key" ;;
        esac
        case "$seen_keys" in
            *" $job_key "*) fail "duplicate job-level key under $job: $job_key" ;;
        esac
        seen_keys="$seen_keys$job_key "
    done <<< "$key_list"
    for req in $required; do
        case "$seen_keys" in
            *" $req "*) ;;
            *) fail "missing job-level key under $job: $req" ;;
        esac
    done
}

validate_timeout() {
    local job="$1" value="$2"
    [[ "$value" =~ ^[0-9]+$ ]] || fail "$job job must set numeric timeout-minutes"
    [ "$value" -ge 1 ] && [ "$value" -le 120 ] || fail "$job timeout-minutes must be between 1 and 120, got $value"
}

validate_job_permissions() {
    local job="$1"
    shift
    local pairs=("$@")
    local block lines count line key val seen=" " pair expected found
    block="$(job_block "$job" | awk '/^    permissions:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"
    lines="$(printf '%s\n' "$block" | sed -E 's/^[[:space:]]+//; s/[[:space:]]+$//' | grep . || true)"
    count="$(printf '%s\n' "$lines" | grep -c . || true)"
    [ "$count" -eq "${#pairs[@]}" ] || fail "$job job must declare exactly ${#pairs[@]} permissions (${pairs[*]})"
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        case "$line" in
            *:*) ;;
            *) fail "$job job has invalid permissions line: $line" ;;
        esac
        key="$(normalize_scalar "${line%%:*}")"
        val="$(normalize_scalar "${line#*:}")"
        pair="$key=$val"
        found=0
        for expected in "${pairs[@]}"; do
            [ "$pair" = "$expected" ] && found=1
        done
        [ "$found" -eq 1 ] || fail "$job job has unexpected permission: $pair"
        case "$seen" in
            *" $pair "*) fail "$job job has duplicate permission: $pair" ;;
        esac
        seen="$seen$pair "
    done <<< "$lines"
    for expected in "${pairs[@]}"; do
        case "$seen" in
            *" $expected "*) ;;
            *) fail "$job job must declare exact permissions: ${pairs[*]}" ;;
        esac
    done
}

# Per-job step parsing helpers.
split_job_steps() {
    local job="$1" block steps_block
    block="$(job_block "$job")"
    grep -q '^    steps:$' <<< "$block" || fail "$job job is missing steps"
    steps_block="$(printf '%s\n' "$block" | awk '/^    steps:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"
    printf '%s\n' "$steps_block" | awk -v dir="$tmpdir" -v job="$job" '
        /^      - name: / { n++; f = dir "/" job "-step-" n ".txt" }
        n > 0 { print > f }
        END { print n > (dir "/" job "-step-count") }
    '
    local count list_count
    count="$(cat "$tmpdir/$job-step-count")"
    [ "$count" -ge 1 ] || fail "no steps found in $job job"
    list_count="$(printf '%s\n' "$steps_block" | grep -c '^      - ' || true)"
    [ "$count" -eq "$list_count" ] || fail "every step must have a name (job $job: list items $list_count, named steps $count)"
}

step_file() {
    echo "$tmpdir/$1-step-$2.txt"
}

step_count() {
    cat "$tmpdir/$1-step-count"
}

step_name() {
    sed -n 's/^      - name: //p' "$(step_file "$1" "$2")" | head -n 1
}

step_value() {
    sed -n "s/^        $3: //p" "$(step_file "$1" "$2")" | head -n 1
}

step_value_norm() {
    normalize_scalar "$(step_value "$1" "$2" "$3")"
}

step_has_key() {
    grep -q "^        $3:" "$(step_file "$1" "$2")"
}

validate_step_keys() {
    local job="$1" idx="$2" allowed="$3"
    local file key seen=" " name unexpected
    file="$(step_file "$job" "$idx")"
    name="$(step_name "$job" "$idx")"
    unexpected="$(grep -E '^        [^[:space:]]' "$file" | grep -Ev '^        [A-Za-z_][A-Za-z0-9_-]*:' | head -n 1 || true)"
    [ -z "$unexpected" ] || fail "unexpected step-level content in $job step $idx ($name): $unexpected"
    seen="$seen name "
    while IFS= read -r key; do
        [ -n "$key" ] || continue
        case " $allowed " in
            *" $key "*) ;;
            *) fail "unexpected key in $job step $idx ($name): $key" ;;
        esac
        case "$seen" in
            *" $key "*) fail "duplicate key in $job step $idx ($name): $key" ;;
        esac
        seen="$seen$key "
    done < <(sed -n 's/^        \([A-Za-z_][A-Za-z0-9_-]*\):.*/\1/p' "$file")
}

nested_value() {
    local job="$1" i="$2" section="$3" key="$4"
    awk -v section="$section" -v key="$key" '
        BEGIN { in_section = 0; prefix = "          " key ": " }
        $0 == "        " section ":" { in_section = 1; next }
        in_section && /^        [^[:space:]]/ { in_section = 0 }
        in_section && index($0, prefix) == 1 {
            print substr($0, length(prefix) + 1)
            exit
        }
    ' "$(step_file "$job" "$i")"
}

nested_value_norm() {
    normalize_scalar "$(nested_value "$1" "$2" "$3" "$4")"
}

# Print the non-empty lines of a step's nested mapping block (e.g. with/env),
# trimmed of indentation and trailing whitespace.
section_lines() {
    local job="$1" i="$2" section="$3"
    awk -v section="$section" '
        $0 == "        " section ":" { in_section = 1; next }
        in_section && /^        [^[:space:]]/ { in_section = 0 }
        in_section && /^[^[:space:]]/ { in_section = 0 }
        in_section {
            line = $0
            sub(/^[[:space:]]+/, "", line)
            sub(/[[:space:]]+$/, "", line)
            if (length(line) > 0) print line
        }
    ' "$(step_file "$job" "$i")"
}

find_step() {
    local job="$1" wanted="$2" i c name
    c="$(step_count "$job")"
    for i in $(seq 1 "$c"); do
        name="$(step_name "$job" "$i")"
        if [ "$name" = "$wanted" ]; then
            echo "$i"
            return 0
        fi
    done
    return 1
}

must_find_step() {
    find_step "$1" "$2" || fail "missing workflow step in $1 job: $2"
}

# ---------------------------------------------------------------------------
# plan job
# ---------------------------------------------------------------------------
validate_job_keys plan "runs-on timeout-minutes permissions outputs steps" "runs-on timeout-minutes permissions outputs steps"
[ "$(job_key_value_norm plan runs-on)" = "ubuntu-latest" ] || fail "plan job must run on ubuntu-latest"
validate_timeout plan "$(job_key_value_norm plan timeout-minutes)"
validate_job_permissions plan 'contents=read' 'pull-requests=read'

plan_outputs_block="$(job_block plan | awk '/^    outputs:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"
expected_plan_outputs="$(cat <<'EOF'
count: ${{ steps.plan.outputs.count }}
build_count: ${{ steps.plan.outputs.build_count }}
matrix: ${{ steps.plan.outputs.matrix }}
releases: ${{ steps.plan.outputs.releases }}
EOF
)"
[ "$(printf '%s\n' "$plan_outputs_block" | block_trimmed)" = "$expected_plan_outputs" ] \
    || fail "plan job must expose outputs count, build_count, matrix, releases from steps.plan"

split_job_steps plan
[ "$(step_count plan)" -eq 4 ] || fail "plan job must contain exactly the checkout, validation, script-test and plan steps"
expected_plan_steps=("Check out repository" "Validate release workflow" "Test release scripts" "Plan release")
for i in $(seq 1 4); do
    [ "$(step_name plan "$i")" = "${expected_plan_steps[$((i - 1))]}" ] \
        || fail "plan step $i must be '${expected_plan_steps[$((i - 1))]}' (extra/reordered plan steps are not allowed)"
done
validate_step_keys plan 1 "name uses with"
validate_step_keys plan 2 "name run"
validate_step_keys plan 3 "name run"
validate_step_keys plan 4 "name id env run"
plan_checkout=1
plan_validate=2
plan_tests=3
plan_step=4
[ "$(step_value_norm plan "$plan_checkout" uses)" = "actions/checkout@v4" ] || fail "plan checkout must use actions/checkout@v4"
[ "$(nested_value_norm plan "$plan_checkout" with fetch-depth)" = "0" ] || fail "plan checkout must fetch full history (fetch-depth: 0)"
[ "$(nested_value_norm plan "$plan_checkout" with fetch-tags)" = "true" ] || fail "plan checkout must fetch tags (fetch-tags: true)"
[ "$(step_value_norm plan "$plan_validate" run)" = "bash .github/scripts/check-release-workflow.sh" ] || fail "plan validation step must run check-release-workflow.sh on every push (including skip-only/retry-only plans)"
[ "$(step_value_norm plan "$plan_tests" run)" = "bash .github/scripts/test-release-scripts.sh" ] || fail "plan step must run committed release script tests"
[ "$(step_value_norm plan "$plan_step" id)" = "plan" ] || fail "plan step must have id: plan"
[ "$(step_value_norm plan "$plan_step" run)" = "bash .github/scripts/release-plan.sh" ] || fail "plan step must run release-plan.sh"
[ "$(nested_value_norm plan "$plan_step" env GH_TOKEN)" = '${{ github.token }}' ] || fail "plan step must set env GH_TOKEN: \${{ github.token }}"
for idx in "$plan_validate" "$plan_tests" "$plan_step"; do
    if step_has_key plan "$idx" uses; then fail "plan step $idx must not use an external action"; fi
    if step_has_key plan "$idx" if; then fail "plan step $idx must not have an if guard"; fi
done

# ---------------------------------------------------------------------------
# build job
# ---------------------------------------------------------------------------
validate_job_keys build "name needs if runs-on timeout-minutes strategy steps" "name needs if runs-on timeout-minutes strategy steps"
expected_build_name="$(cat <<'EOF'
${{ matrix.release && format('Build v{0} ({1})', matrix.version, matrix.os) || format('Build ({0})', matrix.os) }}
EOF
)"
[ "$(job_key_value_norm build name)" = "$expected_build_name" ] || fail "build job name must use the dynamic release/PR expression"
[ "$(job_key_value_norm build needs)" = "plan" ] || fail "build job must need plan"
[ "$(job_key_value_norm build if)" = "needs.plan.outputs.build_count != '0'" ] || fail "build job must be guarded by needs.plan.outputs.build_count != '0'"
[ "$(job_key_value_norm build runs-on)" = '${{ matrix.os }}' ] || fail "expected runs-on: \${{ matrix.os }}"
validate_timeout build "$(job_key_value_norm build timeout-minutes)"

strategy_block="$(job_block build | awk '/^    strategy:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"
expected_strategy="$(cat <<'EOF'
      fail-fast: false
      matrix: ${{ fromJson(needs.plan.outputs.matrix) }}
EOF
)"
[ "$(printf '%s\n' "$strategy_block")" = "$expected_strategy" ] \
    || fail "build matrix must be fail-fast: false with dynamic matrix fromJson(needs.plan.outputs.matrix)"

split_job_steps build
split_job_steps finalize
count="$(step_count build)"
expected_build_steps=(
    "Check out repository"
    "Validate release workflow"
    "Verify gcc"
    "Verify strip"
    "Bootstrap dependencies (Windows)"
    "Bootstrap dependencies (Linux)"
    "Set fun.ini version"
    "Build (Windows)"
    "Build (Linux)"
    "Save Windows build output"
    "Smoke test (Windows)"
    "Restore Windows build output"
    "Smoke test (Linux)"
    "Upload artifact"
)
[ "$count" -eq "${#expected_build_steps[@]}" ] \
    || fail "build job must contain exactly the expected steps, found $count (extra/reordered steps are not allowed)"
for i in $(seq 1 "$count"); do
    [ "$(step_name build "$i")" = "${expected_build_steps[$((i - 1))]}" ] \
        || fail "build step $i must be '${expected_build_steps[$((i - 1))]}' (extra/reordered steps are not allowed)"
done

# Allowed actions only (no release/publish/third-party steps) and no continue-on-error.
for job in plan build finalize; do
    job_count="$(step_count "$job")"
    for i in $(seq 1 "$job_count"); do
        uses="$(step_value_norm "$job" "$i" uses || true)"
        case "$uses" in
            ''|'actions/checkout@v4'|'actions/upload-artifact@v4') ;;
            'actions/download-artifact@v4')
                [ "$job" = "finalize" ] || fail "actions/download-artifact@v4 is only allowed in the finalize job"
                [ "$(step_name "$job" "$i")" = "Download artifacts" ] \
                    || fail "actions/download-artifact@v4 is only allowed for the finalize Download artifacts step"
                ;;
            *) fail "unexpected action in $job step $i: $uses" ;;
        esac
        if grep -q 'continue-on-error:' "$(step_file "$job" "$i")"; then
            fail "$job step $i must not set continue-on-error (failure gating)"
        fi
    done
done
if grep -q 'continue-on-error:' "$wf"; then
    fail "workflow must not set continue-on-error"
fi

checkout="$(must_find_step build 'Check out repository')"
[ "$checkout" -eq 1 ] || fail "checkout must be the first build step"
[ "$(step_value_norm build "$checkout" uses)" = "actions/checkout@v4" ] || fail "build checkout must use actions/checkout@v4"
[ "$(nested_value_norm build "$checkout" with ref)" = '${{ matrix.commit }}' ] || fail "build checkout ref must be \${{ matrix.commit }}"

validate="$(must_find_step build 'Validate release workflow')"
[ "$(step_value_norm build "$validate" if)" = "runner.os == 'Linux'" ] || fail "validation step must be guarded to Linux"
[ "$(step_value_norm build "$validate" run)" = "bash .github/scripts/check-release-workflow.sh" ] || fail "validation step must run the repository validation script"
if step_has_key build "$validate" uses; then
    fail "validation step must not use an external action"
fi

# Toolchain checks are separate unconditional steps so neither masks the other.
gcc_step="$(must_find_step build 'Verify gcc')"
strip_step="$(must_find_step build 'Verify strip')"
[ "$gcc_step" != "$strip_step" ] || fail "gcc and strip checks must be separate steps"
[ "$(step_value_norm build "$gcc_step" run)" = "gcc --version" ] || fail "Verify gcc must run 'gcc --version'"
[ "$(step_value_norm build "$strip_step" run)" = "strip --version" ] || fail "Verify strip must run 'strip --version'"
if step_has_key build "$gcc_step" if || step_has_key build "$strip_step" if; then
    fail "toolchain checks must run on every matrix leg without if guards"
fi
[ "$checkout" -lt "$validate" ] || fail "checkout must run before workflow validation"
[ "$validate" -lt "$gcc_step" ] && [ "$validate" -lt "$strip_step" ] || fail "workflow validation must run before toolchain checks"

# Bootstrap dependencies: OS-guarded, after toolchain checks and before version rewrite.
boot_win="$(must_find_step build 'Bootstrap dependencies (Windows)')"
boot_linux="$(must_find_step build 'Bootstrap dependencies (Linux)')"
[ "$(step_value_norm build "$boot_win" if)" = "runner.os == 'Windows'" ] || fail "Windows bootstrap must be guarded to Windows"
[ "$(step_value_norm build "$boot_win" shell)" = "pwsh" ] || fail "Windows bootstrap must use pwsh"
[ "$(step_value_norm build "$boot_win" run)" = "pwsh -NoProfile -File bootstrap-fun.ps1" ] || fail "Windows bootstrap must run pwsh -NoProfile -File bootstrap-fun.ps1"
[ "$(step_value_norm build "$boot_linux" if)" = "runner.os == 'Linux'" ] || fail "Linux bootstrap must be guarded to Linux"
[ "$(step_value_norm build "$boot_linux" run)" = "bash bootstrap-fun.sh" ] || fail "Linux bootstrap must run bash bootstrap-fun.sh"
if step_has_key build "$boot_win" uses || step_has_key build "$boot_linux" uses; then
    fail "bootstrap steps must not use an external action"
fi
for boot_idx in "$boot_win" "$boot_linux"; do
    [ "$gcc_step" -lt "$boot_idx" ] && [ "$strip_step" -lt "$boot_idx" ] \
        || fail "bootstrap steps must run after toolchain checks"
done

# Release-entry version rewrite runs before the unchanged build script on both platforms.
rewrite="$(must_find_step build 'Set fun.ini version')"
expected_rewrite_run='bash .github/scripts/set-fun-ini-version.sh fun.ini "${{ matrix.version }}"'
[ "$(step_value_norm build "$rewrite" if)" = "matrix.release" ] || fail "version rewrite step must be guarded by if: matrix.release"
[ "$(step_value_norm build "$rewrite" shell)" = "bash" ] || fail "version rewrite step must use shell: bash"
[ "$(step_value_norm build "$rewrite" run)" = "$expected_rewrite_run" ] \
    || fail "version rewrite step must run bash .github/scripts/set-fun-ini-version.sh fun.ini \"\${{ matrix.version }}\""
if step_has_key build "$rewrite" uses; then
    fail "version rewrite step must not use an external action"
fi

# Committed build scripts, guarded per OS.
build_win="$(must_find_step build 'Build (Windows)')"
build_linux="$(must_find_step build 'Build (Linux)')"
[ "$(step_value_norm build "$build_win" if)" = "runner.os == 'Windows'" ] || fail "Windows build must be guarded to Windows"
[ "$(step_value_norm build "$build_win" run)" = "cmd /c build-windows-amd64.bat" ] || fail "Windows build must run the committed build script unchanged"
[ "$(step_value_norm build "$build_linux" if)" = "runner.os == 'Linux'" ] || fail "Linux build must be guarded to Linux"
[ "$(step_value_norm build "$build_linux" run)" = "./build-linux-amd64.sh" ] || fail "Linux build must run the committed build script unchanged"
[ "$gcc_step" -lt "$build_win" ] && [ "$gcc_step" -lt "$build_linux" ] \
    && [ "$strip_step" -lt "$build_win" ] && [ "$strip_step" -lt "$build_linux" ] \
    || fail "toolchain checks must run before both builds"
[ "$validate" -lt "$rewrite" ] && [ "$gcc_step" -lt "$rewrite" ] && [ "$strip_step" -lt "$rewrite" ] \
    && [ "$boot_win" -lt "$rewrite" ] && [ "$boot_linux" -lt "$rewrite" ] \
    && [ "$rewrite" -lt "$build_win" ] && [ "$rewrite" -lt "$build_linux" ] \
    || fail "version rewrite must run after toolchain checks and bootstrap and before both builds"

# Windows smoke test: save -> smoke -> restore, all guarded to Windows.
save="$(must_find_step build 'Save Windows build output')"
smoke_win="$(must_find_step build 'Smoke test (Windows)')"
restore="$(must_find_step build 'Restore Windows build output')"
smoke_linux="$(must_find_step build 'Smoke test (Linux)')"

if find_step build 'Provision Windows smoke-test prerequisites' >/dev/null 2>&1; then
    fail "Windows smoke-test provisioning step must be removed"
fi
if grep -qF '../fundamental' "$wf"; then
    fail "workflow must not provision a sibling ../fundamental directory"
fi
if grep -qF 'Copy-Item -Path vendor/fundamental' "$wf"; then
    fail "workflow must not copy vendor/fundamental for Windows smoke prerequisites"
fi

for idx in "$save" "$smoke_win" "$restore"; do
    [ "$(step_value_norm build "$idx" if)" = "runner.os == 'Windows'" ] || fail "Windows smoke-test step $idx must be guarded to Windows"
done
[ "$(step_value_norm build "$save" shell)" = "pwsh" ] || fail "save step must use pwsh"
expected_save='Copy-Item -Path build/fun-windows-amd64.exe -Destination "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Force; Copy-Item -Path build-windows-amd64.bat -Destination "$env:RUNNER_TEMP/build-windows-amd64.bat" -Force'
[ "$(step_value_norm build "$save" run)" = "$expected_save" ] || fail "save step must preserve the committed-script binary and tracked build script in RUNNER_TEMP"
[ "$(step_value_norm build "$smoke_win" run)" = "cmd /c smoke-test-windows-amd64.bat" ] || fail "Windows smoke step must run the committed smoke test unchanged"
[ "$(step_value_norm build "$restore" shell)" = "pwsh" ] || fail "restore step must use pwsh"
expected_restore='Copy-Item -Path "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Destination build/fun-windows-amd64.exe -Force; Copy-Item -Path "$env:RUNNER_TEMP/build-windows-amd64.bat" -Destination build-windows-amd64.bat -Force'
[ "$(step_value_norm build "$restore" run)" = "$expected_restore" ] || fail "restore step must restore the committed-script binary and tracked build script before upload"
[ "$build_win" -lt "$save" ] && [ "$save" -lt "$smoke_win" ] && [ "$smoke_win" -lt "$restore" ] || fail "Windows steps must be ordered build -> save -> smoke -> restore"

# Linux smoke test runs directly after the Linux build.
[ "$(step_value_norm build "$smoke_linux" if)" = "runner.os == 'Linux'" ] || fail "Linux smoke step must be guarded to Linux"
[ "$(step_value_norm build "$smoke_linux" run)" = "./smoke-test-linux-amd64.sh" ] || fail "Linux smoke step must run the committed smoke test unchanged"
[ "$build_linux" -lt "$smoke_linux" ] || fail "Linux smoke test must run after the Linux build"

# Upload artifact: v4, exact names/paths, overwrite, fail on missing file, default success gate only.
upload_count=0
upload=""
for i in $(seq 1 "$count"); do
    if [ "$(step_value_norm build "$i" uses || true)" = "actions/upload-artifact@v4" ]; then
        upload_count=$((upload_count + 1))
        upload="$i"
    fi
done
total_upload_count=0
for job in plan build finalize; do
    job_count="$(step_count "$job")"
    for i in $(seq 1 "$job_count"); do
        if [ "$(step_value_norm "$job" "$i" uses || true)" = "actions/upload-artifact@v4" ]; then
            total_upload_count=$((total_upload_count + 1))
        fi
    done
done
[ "$total_upload_count" -eq 1 ] || fail "expected exactly one actions/upload-artifact@v4 step, found $total_upload_count"
[ "$upload_count" -eq 1 ] || fail "expected exactly one actions/upload-artifact@v4 step in build, found $upload_count"
if grep -Eq '^[[:space:]]+if:' "$(step_file build "$upload")"; then
    fail "upload step must not have an if: override (default success gate)"
fi
if step_has_key build "$upload" continue-on-error; then
    fail "upload step must not set continue-on-error"
fi
[ "$(nested_value_norm build "$upload" with name)" = '${{ matrix.artifact }}' ] || fail "upload artifact name must be \${{ matrix.artifact }}"
[ "$(nested_value_norm build "$upload" with path)" = 'build/${{ matrix.asset }}' ] || fail "upload artifact path must be build/\${{ matrix.asset }}"
[ "$(nested_value_norm build "$upload" with overwrite)" = "true" ] || fail "upload must set overwrite: true"
[ "$(nested_value_norm build "$upload" with 'if-no-files-found')" = "error" ] || fail "upload must set if-no-files-found: error"
[ "$upload" -gt "$restore" ] && [ "$upload" -gt "$smoke_linux" ] && [ "$upload" -gt "$smoke_win" ] || fail "artifact upload must run after smoke tests and Windows restore"

# Build steps allow-list: only the expected named steps and their shapes.
validate_step_keys build 1 "name uses with"
validate_step_keys build 2 "name if run"
validate_step_keys build 3 "name run"
validate_step_keys build 4 "name run"
validate_step_keys build 5 "name if shell run"
validate_step_keys build 6 "name if run"
validate_step_keys build 7 "name if shell run"
validate_step_keys build 8 "name if run"
validate_step_keys build 9 "name if run"
validate_step_keys build 10 "name if shell run"
validate_step_keys build 11 "name if run"
validate_step_keys build 12 "name if shell run"
validate_step_keys build 13 "name if run"
validate_step_keys build 14 "name uses with"

# ---------------------------------------------------------------------------
# finalize job
# ---------------------------------------------------------------------------
validate_job_keys finalize "needs if runs-on timeout-minutes permissions steps" "needs if runs-on timeout-minutes permissions steps"
[ "$(job_key_value_norm finalize needs)" = "[plan, build]" ] || fail "finalize job must need [plan, build]"
expected_finalize_if="always() && github.event_name == 'push' && needs.plan.result == 'success' && needs.plan.outputs.count != '0'"
[ "$(job_key_value_norm finalize if)" = "$expected_finalize_if" ] \
    || fail "finalize job must run with always() && push && plan success && count != '0' guard"
[ "$(job_key_value_norm finalize runs-on)" = "ubuntu-latest" ] || fail "finalize job must run on ubuntu-latest"
validate_timeout finalize "$(job_key_value_norm finalize timeout-minutes)"
validate_job_permissions finalize 'contents=write' 'actions=read'

[ "$(step_count finalize)" -eq 3 ] || fail "finalize job must contain exactly the checkout, download-artifacts and finalize steps"
finalize_checkout=1
finalize_download=2
finalize_step=3
validate_step_keys finalize 1 "name uses with"
validate_step_keys finalize 2 "name if uses with"
validate_step_keys finalize 3 "name env run"
[ "$(step_name finalize "$finalize_checkout")" = "Check out repository" ] || fail "finalize step 1 must be Check out repository"
[ "$(step_value_norm finalize "$finalize_checkout" uses)" = "actions/checkout@v4" ] || fail "finalize checkout must use actions/checkout@v4"
# Finalize checkout with block: exactly fetch-depth: 0, fetch-tags: true and the
# deploy-key ssh-key input (no missing, duplicate or extra inputs).
finalize_with_lines="$(section_lines finalize "$finalize_checkout" with)"
[ -n "$finalize_with_lines" ] || fail "finalize checkout must declare a with block"
finalize_with_seen=" "
while IFS= read -r with_line; do
    [ -n "$with_line" ] || continue
    case "$with_line" in
        *:*) ;;
        *) fail "finalize checkout with block has invalid line: $with_line" ;;
    esac
    with_key="$(normalize_scalar "${with_line%%:*}")"
    with_val="$(normalize_scalar "${with_line#*:}")"
    case "$with_key" in
        fetch-depth|fetch-tags|ssh-key) ;;
        *) fail "finalize checkout with block must only set fetch-depth, fetch-tags and ssh-key (unexpected: $with_key)" ;;
    esac
    case "$finalize_with_seen" in
        *" $with_key "*) fail "finalize checkout with block has duplicate key: $with_key" ;;
    esac
    finalize_with_seen="$finalize_with_seen$with_key "
    case "$with_key" in
        fetch-depth)
            [ "$with_val" = "0" ] || fail "finalize checkout must fetch full history (fetch-depth: 0)" ;;
        fetch-tags)
            [ "$with_val" = "true" ] || fail "finalize checkout must fetch tags (fetch-tags: true)" ;;
        ssh-key)
            [ "$with_val" = '${{ secrets.RELEASE_DEPLOY_KEY }}' ] \
                || fail "finalize checkout ssh-key must be exactly \${{ secrets.RELEASE_DEPLOY_KEY }}" ;;
    esac
done <<< "$finalize_with_lines"
for finalize_with_required in fetch-depth fetch-tags ssh-key; do
    case "$finalize_with_seen" in
        *" $finalize_with_required "*) ;;
        *) fail "finalize checkout with block is missing required key: $finalize_with_required" ;;
    esac
done
# The deploy-key secret and ssh-key input are confined to the finalize checkout.
ssh_key_occurrences="$({ grep -oF 'ssh-key' "$wf" || true; } | wc -l | tr -d ' ')"
[ "$ssh_key_occurrences" -eq 1 ] || fail "workflow must configure ssh-key exactly once (finalize checkout), found $ssh_key_occurrences occurrence(s)"
deploy_key_secret_occurrences="$({ grep -oF 'RELEASE_DEPLOY_KEY' "$wf" || true; } | wc -l | tr -d ' ')"
[ "$deploy_key_secret_occurrences" -eq 1 ] || fail "RELEASE_DEPLOY_KEY must be referenced exactly once (finalize checkout ssh-key), found $deploy_key_secret_occurrences occurrence(s)"
for check_job in plan build finalize; do
    check_job_count="$(step_count "$check_job")"
    for check_idx in $(seq 1 "$check_job_count"); do
        if [ "$check_job" = "finalize" ] && [ "$check_idx" -eq "$finalize_checkout" ]; then
            ssh_key_lines="$(grep -cE '^[[:space:]]*ssh-key[[:space:]]*:' "$(step_file "$check_job" "$check_idx")" || true)"
            [ "$ssh_key_lines" -eq 1 ] || fail "finalize checkout must set exactly one ssh-key input"
        elif grep -qE '^[[:space:]]*ssh-key[[:space:]]*:' "$(step_file "$check_job" "$check_idx")"; then
            fail "ssh-key input is only allowed on the finalize checkout (found in $check_job step $check_idx)"
        fi
    done
done
[ "$(step_name finalize "$finalize_download")" = "Download artifacts" ] || fail "finalize step 2 must be Download artifacts"
[ "$(step_value_norm finalize "$finalize_download" if)" = "needs.plan.outputs.build_count != '0'" ] \
    || fail "download artifacts step must be guarded by needs.plan.outputs.build_count != '0'"
[ "$(step_value_norm finalize "$finalize_download" uses)" = "actions/download-artifact@v4" ] \
    || fail "download artifacts step must use actions/download-artifact@v4"
[ "$(nested_value_norm finalize "$finalize_download" with path)" = "artifacts" ] \
    || fail "download artifacts step must set with path: artifacts"
download_with_lines="$(awk '
    /^        with:$/ { in_with = 1; next }
    in_with && /^          / { print; next }
    in_with && /^        [^[:space:]]/ { exit }
    in_with && /^[^[:space:]]/ { exit }
    in_with { print }
' "$(step_file finalize "$finalize_download")")"
expected_download_with="          path: artifacts"
[ "$download_with_lines" = "$expected_download_with" ] \
    || fail "download artifacts step must only set with.path: artifacts"
if step_has_key finalize "$finalize_download" env; then fail "download artifacts step must not set env"; fi
[ "$finalize_download" -lt "$finalize_step" ] || fail "download artifacts step must run before Finalize releases"
[ "$(step_name finalize "$finalize_step")" = "Finalize releases" ] || fail "finalize step 3 must be Finalize releases"
[ "$(step_value_norm finalize "$finalize_step" run)" = "bash .github/scripts/release-finalize.sh" ] || fail "finalize step must run release-finalize.sh"
[ "$(nested_value_norm finalize "$finalize_step" env GH_TOKEN)" = '${{ github.token }}' ] || fail "finalize step must set env GH_TOKEN: \${{ github.token }}"
[ "$(nested_value_norm finalize "$finalize_step" env RELEASES)" = '${{ needs.plan.outputs.releases }}' ] || fail "finalize step must pass env RELEASES: \${{ needs.plan.outputs.releases }}"
[ "$(nested_value_norm finalize "$finalize_step" env ARTIFACTS_DIR)" = "artifacts" ] || fail "finalize step must pass env ARTIFACTS_DIR: artifacts"
if step_has_key finalize "$finalize_step" uses; then fail "finalize step must not use an external action"; fi
if step_has_key finalize "$finalize_step" if; then fail "finalize step must not have an if guard"; fi
download_action_count=0
for job in plan build finalize; do
    job_count="$(step_count "$job")"
    for i in $(seq 1 "$job_count"); do
        if [ "$(step_value_norm "$job" "$i" uses || true)" = "actions/download-artifact@v4" ]; then
            download_action_count=$((download_action_count + 1))
        fi
    done
done
[ "$download_action_count" -eq 1 ] || fail "expected exactly one actions/download-artifact@v4 step, found $download_action_count"

# ---------------------------------------------------------------------------
# Forbidden tokens: no direct git/tag/push/commit, release publication or force-push.
# ---------------------------------------------------------------------------
if grep -Eq '(^|[[:space:]])tags[[:space:]]*:' "$wf"; then
    fail "forbidden token in workflow: tags:"
fi
for token in \
    'git tag' 'git push' 'git commit' 'gh release' \
    'actions/create-release' 'softprops/action-gh-release' 'upload-release-asset' \
    'release-upload' 'upload-release' 'refs/tags' 'publish' \
    'workflow_dispatch' 'pull_request_target' 'schedule:' \
    '--force-with-lease' 'force-with-lease' '--force' 'git rebase' 'rebase'; do
    if grep -qF -- "$token" "$wf"; then
        fail "forbidden token in workflow: $token"
    fi
done

# Release scripts: force-push/rebase tokens are never allowed (task 2.7).
script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for script_name in release-plan.sh release-finalize.sh release-version-commit.sh; do
    script_path="$script_dir/$script_name"
    [ -f "$script_path" ] || fail "missing release script: $script_name"
    for token in '--force-with-lease' 'force-with-lease' '--force' 'git rebase' 'rebase'; do
        if grep -qF -- "$token" "$script_path"; then
            fail "forbidden token in $script_name: $token"
        fi
    done
done
for script_name in set-fun-ini-version.sh test-release-scripts.sh; do
    [ -f "$script_dir/$script_name" ] || fail "missing release script: $script_name"
done

echo "Release workflow validation passed: $workflow"
