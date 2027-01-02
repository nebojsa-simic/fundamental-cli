#!/bin/bash
# fundamental-cli smoke test (Linux)

echo "========================================"
echo "fundamental-cli smoke test (Linux)"
echo "========================================"
echo

ORIG_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SMOKE_DIR="$ORIG_DIR/../fundamental-cli-smoke"
LOCAL_REF="${FUN_SMOKE_LOCAL_FUNDAMENTAL:-}"
PASS=0
FAIL=0

pass() { echo "[PASS] $1"; PASS=$((PASS + 1)); }
fail() { echo "[FAIL] $1"; FAIL=$((FAIL + 1)); exit 1; }

check_file() {
    if [ -f "$1" ]; then
        pass "$1 exists"
    else
        fail "$1 missing"
    fi
}

normalize_script() {
    sed -e 's/\r$//' "$1" \
        | grep -Ev '^[[:space:]]*(#|REM([[:space:]]|$)|@ECHO)' \
        | tr -s '[:space:]' '\n' \
        | sed '/^$/d' \
        | LC_ALL=C sort
}

# -----------------------------------------------------------------------
echo "[SETUP] Clean and create smoke directory"
rm -rf "$SMOKE_DIR"
mkdir -p "$SMOKE_DIR"
pass "smoke dir created"

# -----------------------------------------------------------------------
echo
echo "[BUILD] Build fundamental-cli"
cd "$ORIG_DIR" || fail "enter repository root"
./build-linux-amd64.sh || fail "build-linux-amd64.sh failed"
pass "fun built"

# -----------------------------------------------------------------------
echo
echo "[SETUP] Copy fun to smoke dir"
cp ./build/fun-linux-amd64 "$SMOKE_DIR/fun" || fail "copy fun failed"
chmod +x "$SMOKE_DIR/fun"
pass "fun copied and marked executable"

# -----------------------------------------------------------------------
cd "$SMOKE_DIR" || fail "enter smoke dir"

echo
echo "[INIT] Run: fun init"
./fun init || fail "fun init returned non-zero"
pass "fun init exited 0"

# -----------------------------------------------------------------------
echo
echo "[CHECK] Files created by fun init"
check_file "src/main.c"
check_file "src/cli.c"
check_file "src/cli.h"
check_file "src/commands/cmd_version.c"
check_file "src/commands/cmd_version.h"
check_file "src/commands/cmd_help.c"
check_file "src/commands/cmd_help.h"
check_file "build-linux-amd64.sh"
check_file "build-windows-amd64.bat"
check_file "fun.ini"
check_file "README.md"

# -----------------------------------------------------------------------
echo
echo "[VENDOR] Verify installed fundamental tree"
if [ -n "$LOCAL_REF" ]; then
    echo "[LOCAL] Using sibling fundamental ref: $LOCAL_REF"
    sed -i.bak -E "s|^[[:space:]]*fundamental[[:space:]]*=.*$|fundamental = git+file://../fundamental@${LOCAL_REF}|" fun.ini \
        || fail "rewrite smoke manifest for local fundamental"
    rm -f fun.ini.bak
    SIBLING_DIR="$(cd "$ORIG_DIR/../fundamental" 2>/dev/null && pwd)" \
        || fail "sibling ../fundamental checkout not found"
    RESOLVED_COMMIT="$(git -C "$SIBLING_DIR" rev-parse "${LOCAL_REF}^{commit}" 2>/dev/null | tr 'A-F' 'a-f')" \
        || fail "sibling fundamental ref '$LOCAL_REF' could not be resolved"
    [ -n "$RESOLVED_COMMIT" ] || fail "empty resolved commit for local fundamental"
    ./fun install || fail "fun install (local fundamental) returned non-zero"
    pass "fun install installed local fundamental"
    EXPECTED_VERSION="$RESOLVED_COMMIT"
else
    EXPECTED_VERSION=""
fi

MANIFEST_LINE="$(grep -E '^[[:space:]]*fundamental[[:space:]]*=' fun.ini | head -n 1 | tr -d '\r')"
[ -n "$MANIFEST_LINE" ] || fail "fundamental dependency line missing from fun.ini"
MANIFEST_SPEC="$(printf '%s' "$MANIFEST_LINE" | sed -E 's/^[[:space:]]*fundamental[[:space:]]*=[[:space:]]*//; s/[[:space:]]*$//; s/^"(.*)"$/\1/')"
if [ -z "$LOCAL_REF" ]; then
    EXPECTED_VERSION="$(printf '%s' "$MANIFEST_SPEC" | sed -E 's/^[^@]*@([^#]*).*$/\1/')"
fi
[ -n "$EXPECTED_VERSION" ] || fail "could not derive expected fundamental version from manifest"

check_file "vendor/fundamental/include/fundamental/string/string.h"
printf '%s' "$MANIFEST_SPEC" > expected-marker.txt
printf '%s\n' "$EXPECTED_VERSION" > expected-version.txt
cmp -s vendor/fundamental/.fun-installed expected-marker.txt \
    || fail ".fun-installed marker does not match manifest dependency specification"
pass ".fun-installed matches manifest line"
if [ ! -f vendor/fundamental/VERSION ]; then
    fail "vendor/fundamental/VERSION missing"
fi
cmp -s vendor/fundamental/VERSION expected-version.txt \
    || fail "vendor/fundamental/VERSION does not match expected '$EXPECTED_VERSION'"
pass "vendor/fundamental/VERSION matches $EXPECTED_VERSION"

if [ ! -x build-linux-amd64.sh ]; then
    fail "build-linux-amd64.sh is not executable"
fi
pass "build-linux-amd64.sh is executable"

# -----------------------------------------------------------------------
echo
echo "[BUILD] Run scaffolded build-linux-amd64.sh directly"
cp build-linux-amd64.sh scaffold-template.sh || fail "save scaffold template"
./build-linux-amd64.sh >scaffold-build.log 2>&1 || {
    cat scaffold-build.log
    fail "scaffold build-linux-amd64.sh failed"
}
pass "scaffold build-linux-amd64.sh exited 0"
check_file "build/my-project-linux-amd64"
if [ ! -x "build/my-project-linux-amd64" ]; then
    fail "build/my-project-linux-amd64 is not executable"
fi
pass "build/my-project-linux-amd64 is executable"

if [ -z "$LOCAL_REF" ]; then
    echo
    echo "[SANITIZE] Scaffold script sanitizes version values"
    cp fun.ini fun.ini.sanitize.bak || fail "backup sanitize manifest"
    cp vendor/fundamental/VERSION version.sanitize.bak || fail "backup sanitize VERSION"
    mkdir -p sanitize-logbin
    cat > sanitize-logbin/gcc <<'EOF'
#!/bin/bash
for arg in "$@"; do
    printf '%s\n' "$arg" >> "$GCC_ARGS_LOG"
done
exit 0
EOF
    cat > sanitize-logbin/strip <<'EOF'
#!/bin/bash
exit 0
EOF
    chmod +x sanitize-logbin/gcc sanitize-logbin/strip
    SECRET_VALUE="ghs_SuperSecretToken123"
    restore_sanitize_backups() {
        mv fun.ini.sanitize.bak fun.ini
        mv version.sanitize.bak vendor/fundamental/VERSION
    }
    run_scaffold_sanitize_case() {
        local name="$1" version="$2" fundamental="$3"
        local exp_version="$4" exp_fundamental="$5"
        printf 'version = %s\n' "$version" > fun.ini
        printf '%s\n' "$fundamental" > vendor/fundamental/VERSION
        cp vendor/fundamental/VERSION "expected-$name-version.bin"
        local log="$PWD/gcc-args-$name.log"
        : > "$log"
        if ! env SECRET="$SECRET_VALUE" GCC_ARGS_LOG="$log" \
            PATH="$PWD/sanitize-logbin:$PATH" ./build-linux-amd64.sh \
            >"sanitize-$name.log" 2>&1; then
            cat "sanitize-$name.log"
            restore_sanitize_backups
            fail "scaffold script failed for sanitizer case $name"
        fi
        if [ -e pwn.txt ]; then
            restore_sanitize_backups
            fail "scaffold script executed injected command for case $name"
        fi
        if grep -F -- "$SECRET_VALUE" "$log" >/dev/null; then
            cat "$log"
            restore_sanitize_backups
            fail "scaffold script leaked environment value for case $name"
        fi
        if ! grep -Fx -- "-DFUN_VERSION_STRING=\"$exp_version\"" "$log" >/dev/null; then
            cat "$log"
            restore_sanitize_backups
            fail "scaffold script version define mismatch for case $name"
        fi
        if ! grep -Fx -- "-DFUN_FUNDAMENTAL_VERSION_STRING=\"$exp_fundamental\"" \
            "$log" >/dev/null; then
            cat "$log"
            restore_sanitize_backups
            fail "scaffold script fundamental define mismatch for case $name"
        fi
        if ! cmp -s vendor/fundamental/VERSION "expected-$name-version.bin"; then
            restore_sanitize_backups
            fail "scaffold script modified VERSION file bytes for case $name"
        fi
    }
    run_scaffold_sanitize_case malicious \
        'x"&whoami>pwn.txt&' 'x"&whoami>pwn.txt&' unknown unknown
    run_scaffold_sanitize_case env-placeholder \
        '!SECRET!' '!SECRET!' unknown unknown
    run_scaffold_sanitize_case space 'a b' 'a b' unknown unknown
    run_scaffold_sanitize_case bang 'a!b' 'a!b' unknown unknown
    run_scaffold_sanitize_case safe-rc \
        '1.2.3-rc.1+build' 'v0.3.1' '1.2.3-rc.1+build' 'v0.3.1'
    run_scaffold_sanitize_case safe-commit \
        'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1' \
        'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1'
    restore_sanitize_backups
    pass "scaffold script sanitizes version values without execution"
fi

if [ -z "$LOCAL_REF" ]; then
    echo
    echo "[NEGATIVE] Scaffold script fails fast on compile error"
    cp src/cli.c src-cli-backup.c || fail "backup scaffold source"
    printf '\n#error injected scaffold compile failure\n' >> src/cli.c
    if ./build-linux-amd64.sh >negative-build.log 2>&1; then
        mv src-cli-backup.c src/cli.c
        fail "scaffold script succeeded despite compile error"
    fi
    mv src-cli-backup.c src/cli.c || fail "restore scaffold source"
    if grep -F "Build complete" negative-build.log >/dev/null 2>&1; then
        fail "scaffold script printed Build complete after compile error"
    fi
    pass "scaffold script stops on first failure"
fi

# -----------------------------------------------------------------------
echo
echo "[BUILD] Run: fun build"
./fun build || fail "fun build returned non-zero"
pass "fun build exited 0"

# -----------------------------------------------------------------------
echo
echo "[CHECK] Build output"
check_file "build/my-project-linux-amd64"
if [ ! -x "build/my-project-linux-amd64" ]; then
    fail "build/my-project-linux-amd64 is not executable"
fi
pass "build/my-project-linux-amd64 is executable"

if [ -z "$LOCAL_REF" ]; then
    echo
    echo "[CHECK] Scaffold template matches fun build-generated script"
    normalize_script scaffold-template.sh > normalized-template.txt
    normalize_script build-linux-amd64.sh > normalized-generated.txt
    if ! cmp -s normalized-template.txt normalized-generated.txt; then
        diff -u normalized-template.txt normalized-generated.txt || true
        fail "scaffold script template drift from generated script"
    fi
    pass "scaffold template synchronized with generator output"
fi

# -----------------------------------------------------------------------
echo
echo "[RUN] Execute build/my-project-linux-amd64"
./build/my-project-linux-amd64 || fail "build/my-project-linux-amd64 exited non-zero"
pass "build/my-project-linux-amd64 ran successfully"

# -----------------------------------------------------------------------
echo
echo "[BOOTSTRAP] Run bootstrap fixture tests"
if ! bash "$ORIG_DIR/.github/scripts/test-bootstrap-fun.sh" > "$SMOKE_DIR/bootstrap-fixtures.log" 2>&1; then
    cat "$SMOKE_DIR/bootstrap-fixtures.log"
    fail "bootstrap fixture tests failed"
fi
pass "bootstrap fixture tests passed"

# -----------------------------------------------------------------------
echo
echo "========================================"
echo "Smoke test complete: $PASS passed, $FAIL failed"
echo "========================================"
