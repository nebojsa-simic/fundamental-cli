#!/usr/bin/env bash
# Bootstrap fixture tests for bootstrap-fun.sh using a local loopback HTTP server.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
BOOTSTRAP="$REPO_ROOT/bootstrap-fun.sh"
TMP_ROOT="$(mktemp -d)"
SERVER_PID=""
PASS=0

cleanup() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    chmod -R u+rwX "$TMP_ROOT" 2>/dev/null || true
    rm -rf "$TMP_ROOT"
}
trap cleanup EXIT

pass() { echo "[PASS] $1"; PASS=$((PASS + 1)); }
fail() { echo "[FAIL] $1" >&2; exit 1; }

PYTHON=""
if command -v python3 >/dev/null 2>&1; then
    PYTHON="python3"
elif command -v python >/dev/null 2>&1; then
    PYTHON="python"
else
    fail "python3/python is required for the local HTTP fixture server"
fi

FIX="$TMP_ROOT/www"
mkdir -p "$FIX/v1.2.3"
REQ_LOG="$TMP_ROOT/requests.log"
PORT_FILE="$TMP_ROOT/port"
: > "$REQ_LOG"

cat > "$TMP_ROOT/server.py" <<'PY'
import http.server
import sys

root_dir, port_file, log_file = sys.argv[1:4]

class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=root_dir, **kwargs)

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        with open(log_file, "a") as log:
            log.write(self.path + "\n")
        super().do_GET()

server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
with open(port_file, "w") as f:
    f.write(str(server.server_port))
server.serve_forever()
PY

"$PYTHON" "$TMP_ROOT/server.py" "$FIX" "$PORT_FILE" "$REQ_LOG" \
    >"$TMP_ROOT/server.out" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
    [ -s "$PORT_FILE" ] && break
    sleep 0.05
done
if [ ! -s "$PORT_FILE" ]; then
    cat "$TMP_ROOT/server.out" >&2 || true
    fail "local HTTP fixture server did not start"
fi
PORT="$(cat "$PORT_FILE")"
BASE_URL="http://127.0.0.1:$PORT"
export FUN_BOOTSTRAP_BASE_URL="$BASE_URL"

HEX="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
COMMIT_UPPER="CF640C350E5692DDD0B244B204B7D1D5FF850ED1"
COMMIT_LOWER="cf640c350e5692ddd0b244b204b7d1d5ff850ed1"
LONG256="$(printf 'a%.0s' $(seq 1 256))"

write_fixture() {
    cat > "$FIX/v1.2.3/fun-linux-amd64" <<'SH'
#!/bin/bash
if [ -n "${FIXTURE_INSTALL_LOG:-}" ]; then
    {
        pwd
        for f in .fun-bootstrap-*; do
            [ -e "$f" ] && echo "LEFTOVER:$f"
        done
        for f in vendor/fundamental/.fun-bootstrap-*; do
            [ -e "$f" ] && echo "LEFTOVER_VENDOR:$f"
        done
    } >> "$FIXTURE_INSTALL_LOG"
fi
if [ -n "${FIXTURE_FAIL_EXIT:-}" ]; then
    exit "$FIXTURE_FAIL_EXIT"
fi
mkdir -p vendor/fundamental
if [ "${FIXTURE_VERSION_IS_DIR:-0}" = "1" ]; then
    rm -rf vendor/fundamental/VERSION
    mkdir -p vendor/fundamental/VERSION
    : > vendor/fundamental/VERSION/keep
else
    rm -f vendor/fundamental/VERSION
fi
: > vendor/fundamental/.fun-installed
if [ -n "${FIXTURE_WRITE_VERSION:-}" ]; then
    printf '%s\n' "$FIXTURE_WRITE_VERSION" > vendor/fundamental/VERSION
fi
if [ "${FIXTURE_MAKE_VENDOR_READONLY:-0}" = "1" ]; then
    chmod 555 vendor/fundamental
fi
exit 0
SH
    chmod +x "$FIX/v1.2.3/fun-linux-amd64"
    (cd "$FIX/v1.2.3" && sha256sum fun-linux-amd64 | awk '{print $1 "  fun-linux-amd64"}') \
        > "$FIX/v1.2.3/fun-linux-amd64.sha256"
}

write_fixture

# Stage-location probes: make OS temp env variables point at an unavailable
# foreign path (regular file) and spy on mktemp targets.
FOREIGN_TEMP="$TMP_ROOT/foreign-temp-not-a-directory"
printf 'foreign-temp-sentinel' > "$FOREIGN_TEMP"
MKTEMP_LOG="$TMP_ROOT/mktemp.log"
SPY_BIN="$TMP_ROOT/spybin"
REAL_MKTEMP="$(command -v mktemp)"
mkdir -p "$SPY_BIN"
: > "$MKTEMP_LOG"
cat > "$SPY_BIN/mktemp" <<'EOF'
#!/bin/bash
printf '%s\n' "$*" >> "$MKTEMP_LOG"
exec "$REAL_MKTEMP" "$@"
EOF
chmod +x "$SPY_BIN/mktemp"
export MKTEMP_LOG
export REAL_MKTEMP
export PATH="$SPY_BIN:$PATH"

manifest_for() {
    local version="$1" fundamental="$2"
    cat <<EOF
name = demo
version = $version
description = demo project
entry = src/main.c
output = app
standard = -nostdlib
flags = -fno-builtin -fno-exceptions
cpu = avx512

; dependencies
fundamental = $fundamental
EOF
}

new_repo() {
    local name="$1" version="$2" fundamental="$3"
    local sentinel="${4:-1}"
    local repo="$TMP_ROOT/repo-$name"
    mkdir -p "$repo"
    cp "$BOOTSTRAP" "$repo/bootstrap-fun.sh"
    chmod +x "$repo/bootstrap-fun.sh"
    manifest_for "$version" "$fundamental" > "$repo/fun.ini"
    if [ "$sentinel" = "1" ]; then
        printf OLD > "$repo/fun"
        chmod +x "$repo/fun"
    fi
    printf '%s' "$repo"
}

assert_no_temps() {
    local repo="$1"
    local leftovers
    leftovers="$(find "$repo" -name '.fun-bootstrap-*' -print -quit 2>/dev/null || true)"
    [ -z "$leftovers" ] || fail "leftover bootstrap temp file in $repo: $leftovers"
}

assert_no_temps_anywhere() {
    local leftovers
    leftovers="$(find "$TMP_ROOT" -name '.fun-bootstrap-*' -print -quit 2>/dev/null || true)"
    [ -z "$leftovers" ] || fail "leftover bootstrap temp file outside repo: $leftovers"
}

assert_foreign_temp_untouched() {
    [ -f "$FOREIGN_TEMP" ] || fail "foreign temp path changed type"
    [ "$(cat "$FOREIGN_TEMP")" = "foreign-temp-sentinel" ] \
        || fail "foreign temp path was written"
}

assert_mktemp_within_repo() {
    local repo="$1" label="$2"
    while IFS= read -r arg; do
        [ -n "$arg" ] || continue
        case "$arg" in
            "$repo"/*) ;;
            *) fail "$label: mktemp target outside repo root: $arg" ;;
        esac
    done < "$MKTEMP_LOG"
    assert_foreign_temp_untouched
    assert_no_temps_anywhere
}

assert_staging_in_repo() {
    local repo="$1" label="$2"
    grep -F -- "$repo/.fun-bootstrap-binary." "$MKTEMP_LOG" >/dev/null \
        || fail "$label: binary staging temp not created in repo root"
    grep -F -- "$repo/.fun-bootstrap-checksum." "$MKTEMP_LOG" >/dev/null \
        || fail "$label: checksum staging temp not created in repo root"
    assert_mktemp_within_repo "$repo" "$label"
}

assert_fixture_binary() {
    local repo="$1"
    cmp -s "$repo/fun" "$FIX/v1.2.3/fun-linux-amd64" || fail "saved binary differs from fixture"
    [ -x "$repo/fun" ] || fail "saved binary is not executable"
}

run_bootstrap_fail() {
    local desc="$1" repo="$2" expected="$3"
    shift 3
    local out="$TMP_ROOT/out.log"
    local rc=0
    : > "$MKTEMP_LOG"
    if ! (cd "$repo" && env TMPDIR="$FOREIGN_TEMP" TMP="$FOREIGN_TEMP" TEMP="$FOREIGN_TEMP" "$@" bash "$repo/bootstrap-fun.sh") >"$out" 2>&1; then
        rc=1
    fi
    if [ "$rc" -eq 0 ]; then
        cat "$out" >&2 || true
        fail "$desc: expected non-zero exit"
    fi
    if ! grep -F -- "$expected" "$out" >/dev/null 2>&1; then
        cat "$out" >&2 || true
        fail "$desc: missing error '$expected'"
    fi
    assert_mktemp_within_repo "$repo" "$desc"
}

assert_failure_state() {
    local desc="$1" repo="$2"
    [ "$(cat "$repo/fun")" = "OLD" ] || fail "$desc: existing fun modified"
    [ ! -e "$repo/vendor" ] || fail "$desc: vendor created"
    assert_no_temps "$repo"
    assert_no_temps_anywhere
    assert_foreign_temp_untouched
}

LAST_LOG="$TMP_ROOT/install.log"
run_bootstrap_success() {
    local desc="$1" repo="$2"
    shift 2
    : > "$LAST_LOG"
    : > "$MKTEMP_LOG"
    local out="$TMP_ROOT/out.log"
    if ! (cd "$repo" && FIXTURE_INSTALL_LOG="$LAST_LOG" env TMPDIR="$FOREIGN_TEMP" TMP="$FOREIGN_TEMP" TEMP="$FOREIGN_TEMP" "$@" bash "$repo/bootstrap-fun.sh") >"$out" 2>&1; then
        cat "$out" >&2 || true
        fail "$desc: bootstrap failed"
    fi
    local cwd_line
    cwd_line="$(head -n 1 "$LAST_LOG")"
    [ "$cwd_line" = "$repo" ] || fail "$desc: install cwd '$cwd_line' is not repo root '$repo'"
    if grep -q '^LEFTOVER' "$LAST_LOG"; then
        cat "$LAST_LOG" >&2 || true
        fail "$desc: bootstrap temp left during install"
    fi
    assert_no_temps "$repo"
    assert_staging_in_repo "$repo" "$desc"
}

# --- default official URL is unchanged, override restricted to http/https ---
grep -F "https://github.com/nebojsa-simic/fundamental-cli/releases/download" "$BOOTSTRAP" >/dev/null \
    || fail "default official release URL missing from bootstrap-fun.sh"
pass "default official release URL preserved"

declare -a failure_cases=(
    "missing-fun-ini|"
    "missing-version|name = demo"
    "invalid-version|name = demo\\nversion = nope"
)
for entry in "${failure_cases[@]}"; do
    name="${entry%%|*}"
    content="${entry#*|}"
    repo="$TMP_ROOT/repo-$name"
    mkdir -p "$repo"
    cp "$BOOTSTRAP" "$repo/bootstrap-fun.sh"
    chmod +x "$repo/bootstrap-fun.sh"
    if [ -n "$content" ]; then
        printf '%b\n' "$content" > "$repo/fun.ini"
    fi
    printf OLD > "$repo/fun"
    chmod +x "$repo/fun"
    : > "$REQ_LOG"
    expected="fun.ini not found"
    if [ "$name" = "missing-version" ]; then
        expected="missing version in fun.ini"
    elif [ "$name" = "invalid-version" ]; then
        expected="invalid version 'nope'"
    fi
    run_bootstrap_fail "$name" "$repo" "$expected"
    [ ! -s "$REQ_LOG" ] || fail "$name: unexpected HTTP request before version validation"
    assert_failure_state "$name" "$repo"
done
pass "missing/invalid manifest version fails before any request"

repo="$(new_repo bad-base-url 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
: > "$REQ_LOG"
run_bootstrap_fail "invalid base URL" "$repo" "invalid FUN_BOOTSTRAP_BASE_URL" \
    "FUN_BOOTSTRAP_BASE_URL=file:///tmp/fixture"
[ ! -s "$REQ_LOG" ] || fail "invalid base URL: unexpected request"
assert_failure_state "invalid base URL" "$repo"
pass "invalid FUN_BOOTSTRAP_BASE_URL rejected"

# --- download/checksum failures ---
repo="$(new_repo asset-404 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
rm -f "$FIX/v1.2.3/fun-linux-amd64"
run_bootstrap_fail "asset 404" "$repo" "failed to download"
assert_failure_state "asset 404" "$repo"
write_fixture
pass "missing asset download fails without replacing binary"

repo="$(new_repo checksum-404 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
rm -f "$FIX/v1.2.3/fun-linux-amd64.sha256"
run_bootstrap_fail "checksum 404" "$repo" "failed to download"
assert_failure_state "checksum 404" "$repo"
write_fixture
pass "missing checksum download fails without replacing binary"

repo="$(new_repo network-fail 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
run_bootstrap_fail "network failure" "$repo" "failed to download" \
    "FUN_BOOTSTRAP_BASE_URL=http://127.0.0.1:1"
assert_failure_state "network failure" "$repo"
pass "network failure fails without replacing binary"

for token in "" "abc" "$(printf 'a%.0s' $(seq 1 63))" "$(printf 'a%.0s' $(seq 1 65))" \
    "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"; do
    repo="$(new_repo malformed 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
    printf '%s\n' "$token" > "$FIX/v1.2.3/fun-linux-amd64.sha256"
    run_bootstrap_fail "malformed checksum" "$repo" "malformed checksum file"
    assert_failure_state "malformed checksum" "$repo"
done
write_fixture
pass "malformed checksum tokens rejected"

repo="$(new_repo mismatch 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
printf '%s\n' "$(printf '0%.0s' $(seq 1 64))  fun-linux-amd64" > "$FIX/v1.2.3/fun-linux-amd64.sha256"
run_bootstrap_fail "checksum mismatch" "$repo" "SHA-256 mismatch"
assert_failure_state "checksum mismatch" "$repo"
write_fixture
pass "checksum mismatch rejected"

repo="$(new_repo install-fail 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
out="$TMP_ROOT/out.log"
rc=0
: > "$MKTEMP_LOG"
if ! (cd "$repo" && FIXTURE_INSTALL_LOG="$LAST_LOG" FIXTURE_FAIL_EXIT=7 env TMPDIR="$FOREIGN_TEMP" TMP="$FOREIGN_TEMP" TEMP="$FOREIGN_TEMP" bash "$repo/bootstrap-fun.sh") >"$out" 2>&1; then
    rc=1
fi
[ "$rc" -ne 0 ] || fail "install failure: expected non-zero exit"
grep -F "Error: fun install failed" "$out" >/dev/null || fail "install failure: missing error"
assert_fixture_binary "$repo"
[ ! -e "$repo/vendor" ] || fail "install failure: vendor created"
assert_no_temps "$repo"
assert_staging_in_repo "$repo" "install failure"
pass "fun install failure propagates non-zero"

# --- success, staging cleanup, fallback derivation/preservation ---
repo="$(new_repo success 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
run_bootstrap_success "success" "$repo"
assert_fixture_binary "$repo"
printf 'v0.3.1\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "fallback VERSION mismatch"
[ -f "$repo/vendor/fundamental/.fun-installed" ] || fail "install marker missing"
assert_no_temps "$repo"
pass "success saves verified executable and derives fallback VERSION atomically"

repo="$(new_repo new-fun 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
run_bootstrap_success "new fun VERSION" "$repo" FIXTURE_WRITE_VERSION=v0.9.0
printf 'v0.9.0\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "installer-written VERSION was overwritten"
pass "installer-authored VERSION preserved byte-identically"

repo="$(new_repo commit-lower 1.2.3 "github://owner/repo@$COMMIT_UPPER#sha256=$HEX")"
run_bootstrap_success "uppercase commit fallback" "$repo"
printf '%s\n' "$COMMIT_LOWER" > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "uppercase commit fallback not lowercased"
pass "40-hex commit fallback lowercased"

repo="$(new_repo safe-tag 1.2.3 "github://owner/repo@v1.2.3-rc.1+build#sha256=$HEX")"
run_bootstrap_success "safe tag fallback" "$repo"
printf 'v1.2.3-rc.1+build\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "safe allowlisted tag fallback mismatch"
pass "safe allowlisted tag fallback derived"

# --- non-derivable manifest specs are silent no-ops ---
non_derivable=(
    "github://owner/repo"
    "github://owner/repo@latest#sha256=$HEX"
    "git+file://../fundamental@v0.3.1"
    "github://owner/repo@v0.3.1"
    "github://owner/repo@bad\"ref#sha256=$HEX"
    "github://owner/repo@$LONG256#sha256=$HEX"
    "github://owner/repo@v1#sha256=$HEX#extra"
    "github://owner/repo@v1#sha256=short"
)
idx=0
for spec in "${non_derivable[@]}"; do
    idx=$((idx + 1))
    repo="$(new_repo "nonderive-$idx" 1.2.3 "$spec")"
    run_bootstrap_success "non-derivable $idx" "$repo"
    [ ! -e "$repo/vendor/fundamental/VERSION" ] \
        || fail "non-derivable spec wrote VERSION: $spec"
done
pass "non-derivable manifest specs leave VERSION absent"

# --- pin change does not retain stale fallback ---
repo="$TMP_ROOT/repo-pin-change"
mkdir -p "$repo"
cp "$BOOTSTRAP" "$repo/bootstrap-fun.sh"
chmod +x "$repo/bootstrap-fun.sh"
manifest_for 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX" > "$repo/fun.ini"
run_bootstrap_success "pin-change initial" "$repo"
printf 'v0.3.1\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "pin-change initial VERSION mismatch"
manifest_for 1.2.3 "github://owner/repo@v0.4.0#sha256=$HEX" > "$repo/fun.ini"
run_bootstrap_success "pin-change updated" "$repo"
printf 'v0.4.0\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "pin-change stale VERSION retained"
manifest_for 1.2.3 "github://owner/repo@latest#sha256=$HEX" > "$repo/fun.ini"
run_bootstrap_success "pin-change non-derivable" "$repo"
[ ! -e "$repo/vendor/fundamental/VERSION" ] \
    || fail "pin-change stale fallback retained after non-derivable pin"
pass "pin change removes stale fallback VERSION"

# --- outside-repo-root invocation and destination replacement when absent ---
repo="$TMP_ROOT/repo-outside"
mkdir -p "$repo" "$TMP_ROOT/outside"
cp "$BOOTSTRAP" "$repo/bootstrap-fun.sh"
chmod +x "$repo/bootstrap-fun.sh"
manifest_for 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX" > "$repo/fun.ini"
printf 'caller-sentinel' > "$TMP_ROOT/outside/caller-sentinel.txt"
cp "$TMP_ROOT/outside/caller-sentinel.txt" "$TMP_ROOT/outside-sentinel.expected"
: > "$LAST_LOG"
: > "$MKTEMP_LOG"
out="$TMP_ROOT/out.log"
if ! (cd "$TMP_ROOT/outside" && FIXTURE_INSTALL_LOG="$LAST_LOG" env TMPDIR="$FOREIGN_TEMP" TMP="$FOREIGN_TEMP" TEMP="$FOREIGN_TEMP" bash "$repo/bootstrap-fun.sh") >"$out" 2>&1; then
    cat "$out" >&2 || true
    fail "outside-root invocation failed"
fi
[ "$(head -n 1 "$LAST_LOG")" = "$repo" ] || fail "outside-root install cwd mismatch"
[ ! -e "$TMP_ROOT/outside/fun" ] && [ ! -e "$TMP_ROOT/outside/vendor" ] \
    || fail "outside-root invocation wrote into caller directory"
[ "$(ls -A "$TMP_ROOT/outside")" = "caller-sentinel.txt" ] \
    || fail "outside-root invocation modified caller directory contents"
cmp -s "$TMP_ROOT/outside/caller-sentinel.txt" "$TMP_ROOT/outside-sentinel.expected" \
    || fail "outside-root invocation modified caller sentinel"
assert_fixture_binary "$repo"
printf 'v0.3.1\n' > "$TMP_ROOT/expected.version"
cmp -s "$repo/vendor/fundamental/VERSION" "$TMP_ROOT/expected.version" \
    || fail "outside-root fallback VERSION mismatch"
assert_no_temps "$repo"
assert_staging_in_repo "$repo" "outside-root"
pass "outside-root invocation installs into repo root and leaves caller clean"

# --- fallback atomic write failure (non-root POSIX) ---
if [ "$(id -u)" -ne 0 ]; then
    repo="$(new_repo fallback-ro 1.2.3 "github://owner/repo@v0.3.1#sha256=$HEX")"
    out="$TMP_ROOT/out.log"
    rc=0
    : > "$MKTEMP_LOG"
    if ! (cd "$repo" && FIXTURE_INSTALL_LOG="$LAST_LOG" FIXTURE_MAKE_VENDOR_READONLY=1 env TMPDIR="$FOREIGN_TEMP" TMP="$FOREIGN_TEMP" TEMP="$FOREIGN_TEMP" bash "$repo/bootstrap-fun.sh") >"$out" 2>&1; then
        rc=1
    fi
    [ "$rc" -ne 0 ] || fail "read-only vendor fallback write should fail"
    [ ! -e "$repo/vendor/fundamental/VERSION" ] \
        || fail "read-only fallback failure left VERSION"
    chmod -R u+rwX "$repo/vendor/fundamental" 2>/dev/null || true
    assert_no_temps "$repo"
    assert_staging_in_repo "$repo" "fallback read-only"
    pass "fallback VERSION write failure leaves no partial VERSION/temp"
fi

echo "Bootstrap fixture tests passed: $PASS"
