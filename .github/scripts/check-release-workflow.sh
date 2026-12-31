#!/usr/bin/env bash
# Validate the release workflow invariants that keep CI build/smoke/upload safe.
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
tr -d '\r' < "$workflow" \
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

# Top-level shape: name, on, permissions, jobs only.
unexpected_top_line="$(awk '/^[^[:space:]]/ && $0 !~ /^(name|on|permissions|jobs)[[:space:]]*:/ { print; exit }' "$wf")"
[ -z "$unexpected_top_line" ] || fail "unexpected top-level content: $unexpected_top_line"
top_keys="$(awk -F: '/^[A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { k=$1; gsub(/[[:space:]]+$/, "", k); printf "%s ", k }' "$wf")"
[ "$top_keys" = "name on permissions jobs " ] || fail "unexpected top-level keys: $top_keys"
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

# Exactly one build job with only allowed job-level keys.
jobs_block="$(awk '/^jobs[[:space:]]*:/{f=1;next} f' "$wf")"
bad_jobs_line="$(printf '%s\n' "$jobs_block" | awk '$0 != "  build:" && $0 !~ /^    / { print; exit }')"
[ -z "$bad_jobs_line" ] || fail "unexpected content in jobs: $bad_jobs_line"
[ "$(printf '%s\n' "$jobs_block" | grep -cx '  build:' || true)" -eq 1 ] || fail "expected a single 'build' job"

job_block="$(printf '%s\n' "$jobs_block" | awk '/^  build:$/{f=1;next} f && /^  [^[:space:]]/{exit} f')"
bad_job_line="$(printf '%s\n' "$job_block" | awk '!/^    /{ print; exit }')"
[ -z "$bad_job_line" ] || fail "unexpected job-level content under build: $bad_job_line"
unexpected_job_line="$(printf '%s\n' "$job_block" | awk '/^    [^[:space:]]/ && $0 !~ /^    [A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { print; exit }')"
[ -z "$unexpected_job_line" ] || fail "unexpected job-level content under build: $unexpected_job_line"
job_key_list="$(printf '%s\n' "$job_block" | awk '/^    [A-Za-z_][A-Za-z0-9_-]*[[:space:]]*:/ { line=$0; sub(/^    /, "", line); sub(/[[:space:]]*:.*/, "", line); print line }')"
seen_job_keys=" "
while IFS= read -r job_key; do
    [ -n "$job_key" ] || continue
    case "$job_key" in
        name|runs-on|timeout-minutes|strategy|steps) ;;
        *) fail "unexpected job-level key under build: $job_key" ;;
    esac
    case "$seen_job_keys" in
        *" $job_key "*) fail "duplicate job-level key under build: $job_key" ;;
    esac
    seen_job_keys="$seen_job_keys$job_key "
done <<< "$job_key_list"
for required_key in name runs-on timeout-minutes strategy steps; do
    case "$seen_job_keys" in
        *" $required_key "*) ;;
        *) fail "missing job-level key under build: $required_key" ;;
    esac
done

printf '%s\n' "$job_block" | grep -qxF '    runs-on: ${{ matrix.os }}' || fail "expected runs-on: \${{ matrix.os }}"
timeout_line="$(printf '%s\n' "$job_block" | grep -E '^    timeout-minutes[[:space:]]*:[[:space:]]*[0-9]+$' || true)"
[ -n "$timeout_line" ] || fail "build job must set timeout-minutes to bound hung runs"
timeout_value="$(printf '%s' "$timeout_line" | sed -E 's/^[^:]*:[[:space:]]*//')"
[ "$timeout_value" -ge 1 ] && [ "$timeout_value" -le 120 ] || fail "timeout-minutes must be between 1 and 120, got $timeout_value"

strategy_block="$(printf '%s\n' "$job_block" | awk '/^    strategy:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"
expected_strategy=$'      fail-fast: false\n      matrix:\n        include:\n          - os: windows-latest\n            artifact: fun-windows-amd64.exe\n          - os: ubuntu-latest\n            artifact: fun-linux-amd64'
[ "$strategy_block" = "$expected_strategy" ] || fail "matrix must be fail-fast: false with windows-latest/fun-windows-amd64.exe and ubuntu-latest/fun-linux-amd64"

grep -q '^    steps:$' <<< "$job_block" || fail "build job is missing steps"
steps_block="$(printf '%s\n' "$job_block" | awk '/^    steps:$/{f=1;next} f && /^    [^[:space:]]/{exit} f')"

# Split steps into one file per step for structural assertions.
awk -v dir="$tmpdir" '
    /^      - name: / {
        n++
        f = dir "/step-" n ".txt"
    }
    n > 0 { print > f }
    END { print n > (dir "/step-count") }
' "$wf"
count="$(cat "$tmpdir/step-count")"
[ "$count" -ge 1 ] || fail "no steps found in build job"
list_count="$(printf '%s\n' "$steps_block" | grep -c '^      - ' || true)"
[ "$count" -eq "$list_count" ] || fail "every step must have a name (step list items: $list_count, named steps: $count)"

step_file() {
    echo "$tmpdir/step-$1.txt"
}

step_has_key() {
    grep -q "^        $2:" "$(step_file "$1")"
}

step_value() {
    sed -n "s/^        $2: //p" "$(step_file "$1")" | head -n 1
}

with_value() {
    sed -n "s/^          $2: //p" "$(step_file "$1")" | head -n 1
}

find_step() {
    local wanted="$1" i name
    for i in $(seq 1 "$count"); do
        name="$(sed -n 's/^      - name: //p' "$(step_file "$i")" | head -n 1)"
        if [ "$name" = "$wanted" ]; then
            echo "$i"
            return 0
        fi
    done
    return 1
}

must_find_step() {
    find_step "$1" || fail "missing workflow step: $1"
}

# Allowed actions only (no release/publish/third-party steps) and no continue-on-error.
for i in $(seq 1 "$count"); do
    uses="$(step_value "$i" uses || true)"
    case "$uses" in
        ''|'actions/checkout@v4'|'actions/upload-artifact@v4') ;;
        *) fail "unexpected action in step $i: $uses" ;;
    esac
    if grep -q 'continue-on-error:' "$(step_file "$i")"; then
        fail "step $i must not set continue-on-error (failure gating)"
    fi
done
if grep -q 'continue-on-error:' "$wf"; then
    fail "workflow must not set continue-on-error"
fi

# Checkout is first and the workflow validation script runs on Linux after it.
checkout="$(must_find_step 'Check out repository')"
[ "$checkout" -eq 1 ] || fail "checkout must be the first step"
[ "$(step_value "$checkout" uses)" = "actions/checkout@v4" ] || fail "checkout must use actions/checkout@v4"

validate="$(must_find_step 'Validate release workflow')"
[ "$(step_value "$validate" if)" = "runner.os == 'Linux'" ] || fail "validation step must be guarded to Linux"
[ "$(step_value "$validate" run)" = "bash .github/scripts/check-release-workflow.sh" ] || fail "validation step must run the repository validation script"
if step_has_key "$validate" uses; then
    fail "validation step must not use an external action"
fi

# Toolchain checks are separate unconditional steps so neither masks the other.
gcc_step="$(must_find_step 'Verify gcc')"
strip_step="$(must_find_step 'Verify strip')"
[ "$gcc_step" != "$strip_step" ] || fail "gcc and strip checks must be separate steps"
[ "$(step_value "$gcc_step" run)" = "gcc --version" ] || fail "Verify gcc must run 'gcc --version'"
[ "$(step_value "$strip_step" run)" = "strip --version" ] || fail "Verify strip must run 'strip --version'"
if step_has_key "$gcc_step" if || step_has_key "$strip_step" if; then
    fail "toolchain checks must run on every matrix leg without if guards"
fi
[ "$checkout" -lt "$validate" ] || fail "checkout must run before workflow validation"
[ "$validate" -lt "$gcc_step" ] && [ "$validate" -lt "$strip_step" ] || fail "workflow validation must run before toolchain checks"

# Committed build scripts, guarded per OS.
build_win="$(must_find_step 'Build (Windows)')"
build_linux="$(must_find_step 'Build (Linux)')"
[ "$(step_value "$build_win" if)" = "runner.os == 'Windows'" ] || fail "Windows build must be guarded to Windows"
[ "$(step_value "$build_win" run)" = "cmd /c build-windows-amd64.bat" ] || fail "Windows build must run the committed build script unchanged"
[ "$(step_value "$build_linux" if)" = "runner.os == 'Linux'" ] || fail "Linux build must be guarded to Linux"
[ "$(step_value "$build_linux" run)" = "./build-linux-amd64.sh" ] || fail "Linux build must run the committed build script unchanged"
[ "$gcc_step" -lt "$build_win" ] && [ "$gcc_step" -lt "$build_linux" ] \
    && [ "$strip_step" -lt "$build_win" ] && [ "$strip_step" -lt "$build_linux" ] \
    || fail "toolchain checks must run before both builds"

# Windows smoke test: save -> provision -> smoke -> restore, all guarded to Windows.
save="$(must_find_step 'Save Windows build output')"
provision="$(must_find_step 'Provision Windows smoke-test prerequisites')"
smoke_win="$(must_find_step 'Smoke test (Windows)')"
restore="$(must_find_step 'Restore Windows build output')"
smoke_linux="$(must_find_step 'Smoke test (Linux)')"

for idx in "$save" "$provision" "$smoke_win" "$restore"; do
    [ "$(step_value "$idx" if)" = "runner.os == 'Windows'" ] || fail "Windows smoke-test step $idx must be guarded to Windows"
done
[ "$(step_value "$save" shell)" = "pwsh" ] || fail "save step must use pwsh"
[ "$(step_value "$save" run)" = 'Copy-Item -Path build/fun-windows-amd64.exe -Destination "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Force' ] || fail "save step must preserve the committed-script binary in RUNNER_TEMP"
[ "$(step_value "$provision" shell)" = "pwsh" ] || fail "provision step must use pwsh"
grep -qF 'Copy-Item -Path "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Destination fun.exe -Force' "$(step_file "$provision")" || fail "provision step must copy the saved binary to repo-root fun.exe"
grep -qF 'Copy-Item -Path vendor/fundamental -Destination ../fundamental -Recurse' "$(step_file "$provision")" || fail "provision step must copy vendor/fundamental to sibling ../fundamental"
[ "$(step_value "$smoke_win" run)" = "cmd /c smoke-test-windows-amd64.bat" ] || fail "Windows smoke step must run the committed smoke test unchanged"
[ "$(step_value "$restore" shell)" = "pwsh" ] || fail "restore step must use pwsh"
[ "$(step_value "$restore" run)" = 'Copy-Item -Path "$env:RUNNER_TEMP/fun-windows-amd64.exe" -Destination build/fun-windows-amd64.exe -Force' ] || fail "restore step must restore the committed-script binary before upload"
[ "$build_win" -lt "$save" ] && [ "$save" -lt "$provision" ] && [ "$provision" -lt "$smoke_win" ] && [ "$smoke_win" -lt "$restore" ] || fail "Windows steps must be ordered build -> save -> provision -> smoke -> restore"

# Linux smoke test runs directly after the Linux build.
[ "$(step_value "$smoke_linux" if)" = "runner.os == 'Linux'" ] || fail "Linux smoke step must be guarded to Linux"
[ "$(step_value "$smoke_linux" run)" = "./smoke-test-linux-amd64.sh" ] || fail "Linux smoke step must run the committed smoke test unchanged"
[ "$build_linux" -lt "$smoke_linux" ] || fail "Linux smoke test must run after the Linux build"

# Upload artifact: v4, exact names/paths, fail on missing file, default success gate only.
upload_count=0
upload=""
for i in $(seq 1 "$count"); do
    if [ "$(step_value "$i" uses || true)" = "actions/upload-artifact@v4" ]; then
        upload_count=$((upload_count + 1))
        upload="$i"
    fi
done
[ "$upload_count" -eq 1 ] || fail "expected exactly one actions/upload-artifact@v4 step, found $upload_count"
if grep -Eq '^[[:space:]]+if:' "$(step_file "$upload")"; then
    fail "upload step must not have an if: override (default success gate)"
fi
if step_has_key "$upload" continue-on-error; then
    fail "upload step must not set continue-on-error"
fi
[ "$(with_value "$upload" name)" = '${{ matrix.artifact }}' ] || fail "upload artifact name must be \${{ matrix.artifact }}"
[ "$(with_value "$upload" path)" = 'build/${{ matrix.artifact }}' ] || fail "upload artifact path must be build/\${{ matrix.artifact }}"
[ "$(with_value "$upload" 'if-no-files-found')" = "error" ] || fail "upload must set if-no-files-found: error"
[ "$upload" -gt "$restore" ] && [ "$upload" -gt "$smoke_linux" ] && [ "$upload" -gt "$smoke_win" ] || fail "artifact upload must run after smoke tests and Windows restore"

# No tag, GitHub Release, commit-push or publish steps in this slice.
for token in \
    'git tag' 'git push' 'git commit' 'gh release' \
    'actions/create-release' 'softprops/action-gh-release' 'upload-release-asset' \
    'refs/tags' 'tags:' 'publish' 'workflow_dispatch' 'pull_request_target' 'schedule:'; do
    if grep -qF "$token" "$wf"; then
        fail "forbidden token in workflow: $token"
    fi
done

echo "Release workflow validation passed: $workflow"
