#!/bin/bash
# Offline CLI checks for dependency commands (Linux AMD64)
# Run from: tests/dependency-commands/

set -u

ORIG_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="$ORIG_DIR/cli-work"
FUN_SRC="$ORIG_DIR/../../build/fun-linux-amd64"
PASS=0
FAIL=0

pass() { echo "[PASS] $1"; PASS=$((PASS + 1)); }
fail() {
    echo "[FAIL] $1"
    FAIL=$((FAIL + 1))
    cd "$ORIG_DIR" || true
    rm -rf "$WORK"
    exit 1
}

run_case() {
    EXPECT="$1"
    shift
    ./fun "$@" >out.txt 2>err.txt
    RC=$?
    if [ "$RC" -ne "$EXPECT" ]; then
        echo "command: fun $*"
        echo "exit=$RC expected=$EXPECT"
        echo "--- stdout ---"
        cat out.txt
        echo "--- stderr ---"
        cat err.txt
        fail "unexpected exit status"
    fi
}

assert_empty() {
    if [ -s "$1" ]; then
        echo "--- $1 ---"
        cat "$1"
        fail "$2"
    fi
}

assert_line() {
    if ! grep -Fx -- "$2" "$1" >/dev/null; then
        echo "--- $1 ---"
        cat "$1"
        fail "$3"
    fi
}

assert_contains() {
    if ! grep -F -- "$2" "$1" >/dev/null; then
        echo "--- $1 ---"
        cat "$1"
        fail "$3"
    fi
}

assert_no_pattern() {
    if grep -F -- "$2" "$1" >/dev/null; then
        echo "--- $1 ---"
        cat "$1"
        fail "$3"
    fi
}

assert_equal() {
    if ! cmp -s "$1" "$2"; then
        fail "$3"
    fi
}

assert_exists() {
    if [ ! -e "$1" ]; then
        fail "$2: missing $1"
    fi
}

assert_absent() {
    if [ -e "$1" ]; then
        fail "$2: unexpected $1"
    fi
}

if [ ! -f "$FUN_SRC" ]; then
    echo "[FAIL] missing built binary $FUN_SRC"
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$WORK"
cp "$FUN_SRC" "$WORK/fun" || fail "copy fun binary"
chmod +x "$WORK/fun"
pass "fun binary copied to scratch project"
cd "$WORK" || fail "enter scratch project"

cat > fixture-empty.ini <<'EOF'
name = my-project
version = 0.1.0
description = My fundamental CLI app
entry = src/main.c
output = app.exe
standard = -nostdlib
flags = -fno-builtin -fno-exceptions
cpu = avx512

; dependencies
EOF

cat > fixture-deps.ini <<'EOF'
name = my-project
version = 0.1.0
description = My fundamental CLI app
entry = src/main.c
output = app.exe
standard = -nostdlib
flags = -fno-builtin -fno-exceptions
cpu = avx512

; dependencies
shared = file://shared
other = file://other
EOF

cat > fixture-removed.ini <<'EOF'
name = my-project
version = 0.1.0
description = My fundamental CLI app
entry = src/main.c
output = app.exe
standard = -nostdlib
flags = -fno-builtin -fno-exceptions
cpu = avx512

; dependencies
other = file://other
EOF

printf 'SENTINEL\n' > fixture-sentinel.ini

mkdir -p shared other
printf 'int shared;\n' > shared/lib.c
printf 'int other;\n' > other/lib.c

# --- Wrong argument counts for all five commands -------------------------
cp fixture-empty.ini fun.ini

run_case 1 add
assert_empty out.txt "add usage stdout should be empty"
assert_line err.txt "Error: usage: fun add <spec>" "add usage stderr line"
assert_equal fun.ini fixture-empty.ini "add usage must not change manifest"

run_case 1 install extra
assert_empty out.txt "install usage stdout should be empty"
assert_line err.txt "Error: usage: fun install" "install usage stderr line"
assert_equal fun.ini fixture-empty.ini "install usage must not change manifest"

run_case 1 remove
assert_empty out.txt "remove usage stdout should be empty"
assert_line err.txt "Error: usage: fun remove <name>" "remove usage stderr line"
assert_equal fun.ini fixture-empty.ini "remove usage must not change manifest"

run_case 1 remove a b
assert_empty out.txt "remove too many stdout should be empty"
assert_line err.txt "Error: usage: fun remove <name>" "remove too many stderr line"
assert_equal fun.ini fixture-empty.ini "remove too many unchanged manifest"

run_case 1 list extra
assert_empty out.txt "list usage stdout should be empty"
assert_line err.txt "Error: usage: fun list" "list usage stderr line"
assert_equal fun.ini fixture-empty.ini "list usage must not change manifest"

run_case 1 update onlyname
assert_empty out.txt "update one operand stdout should be empty"
assert_line err.txt "Error: usage: fun update [<name> <reference>]" "update one operand stderr line"
assert_equal fun.ini fixture-empty.ini "update one operand unchanged manifest"

run_case 1 update a b c
assert_empty out.txt "update three operands stdout should be empty"
assert_line err.txt "Error: usage: fun update [<name> <reference>]" "update three operands stderr line"
assert_equal fun.ini fixture-empty.ini "update three operands unchanged manifest"
pass "wrong argument counts report exact usage errors"

# --- Invalid spec/name, missing target, empty install --------------------
cp fixture-empty.ini fun.ini

run_case 1 add not-a-spec
assert_empty out.txt "invalid spec stdout empty"
assert_line err.txt "Error: invalid dependency specification: Dependency specification is missing a URL scheme" "invalid spec stderr line"
assert_equal fun.ini fixture-empty.ini "invalid spec unchanged manifest"
assert_absent vendor "invalid spec created vendor"

run_case 1 remove .fun-x
assert_empty out.txt "invalid name stdout empty"
assert_line err.txt "Error: Manifest dependency name is invalid" "invalid name fixed stderr line"
assert_equal fun.ini fixture-empty.ini "invalid name unchanged manifest"

run_case 0 remove ghost
assert_empty out.txt "ghost remove stdout empty"
assert_line err.txt "Warning: dependency 'ghost' is not in the manifest" "ghost line warning"
assert_line err.txt "Warning: vendor directory for 'ghost' is absent" "ghost vendor warning"
assert_equal fun.ini fixture-empty.ini "ghost remove manifest unchanged"

run_case 0 install
assert_empty out.txt "empty install stdout empty"
assert_empty err.txt "empty install stderr empty"
assert_equal fun.ini fixture-empty.ini "empty install manifest unchanged"

rm -f fun.ini
run_case 1 add file://shared
assert_line err.txt "fun.ini: Manifest file fun.ini was not found" "missing manifest diagnostic"
assert_absent fun.ini "missing manifest add created manifest"
pass "invalid input and empty install checks"

# --- Add, duplicate, install, marker/manifest bytes ---------------------
cp fixture-empty.ini fun.ini
cp fixture-empty.ini expected-add.ini
printf 'shared = file://shared\n' >> expected-add.ini
printf '%s' 'file://shared' > expected-shared.marker

run_case 0 add file://shared
assert_line out.txt "Added shared = file://shared" "add file stdout"
assert_empty err.txt "add file stderr empty"
assert_equal fun.ini expected-add.ini "add file manifest bytes"
assert_equal shared/lib.c vendor/shared/lib.c "add file copied tree"
assert_equal vendor/shared/.fun-installed expected-shared.marker "add file marker bytes"

run_case 1 add file://shared
assert_empty out.txt "duplicate add stdout empty"
assert_line err.txt "fun.ini: Dependency already exists in the manifest: key 'shared'" "duplicate add diagnostic"
assert_equal fun.ini expected-add.ini "duplicate add manifest bytes"

rm -rf vendor
run_case 0 install
assert_line out.txt "Installed shared" "install recorded stdout"
assert_empty err.txt "install recorded stderr empty"
assert_equal fun.ini expected-add.ini "install recorded manifest bytes"
assert_equal vendor/shared/.fun-installed expected-shared.marker "install recorded marker bytes"
pass "add, duplicate, install bytes and markers"

# --- List and remove with known dependencies ---------------------------
cp fixture-deps.ini fun.ini
rm -rf vendor
mkdir -p vendor/shared vendor/other
printf '%s' 'file://shared' > vendor/shared/.fun-installed
printf '%s' 'file://other' > vendor/other/.fun-installed

run_case 0 list
if [ "$(wc -l < out.txt)" -ne 2 ]; then
    fail "list expected two rows"
fi
assert_line out.txt $'shared\tfile\t-\tinstalled' "list shared row"
assert_line out.txt $'other\tfile\t-\tinstalled' "list other row"
assert_empty err.txt "list stderr empty"
assert_equal fun.ini fixture-deps.ini "list manifest bytes"

run_case 1 update shared v1
assert_empty out.txt "named file update stdout empty"
assert_line err.txt "Error: cannot re-pin file dependency 'shared'" "named file update rejected"
assert_equal fun.ini fixture-deps.ini "named file update manifest unchanged"

run_case 0 update
assert_line out.txt "Skipped shared (file)" "no-arg update skip shared"
assert_line out.txt "Skipped other (file)" "no-arg update skip other"
assert_empty err.txt "no-arg update stderr empty"
assert_equal fun.ini fixture-deps.ini "no-arg update manifest unchanged"

run_case 0 remove shared
assert_line out.txt "Removed shared" "remove shared stdout"
assert_empty err.txt "remove shared stderr empty"
assert_equal fun.ini fixture-removed.ini "remove shared manifest bytes"
assert_absent vendor/shared "remove shared did not remove vendor dir"
assert_exists vendor/other/.fun-installed "remove shared touched other vendor"

run_case 0 list
if [ "$(wc -l < out.txt)" -ne 1 ]; then
    fail "list after remove expected one row"
fi
assert_line out.txt $'other\tfile\t-\tinstalled' "list remaining row"
assert_equal fun.ini fixture-removed.ini "list after remove manifest bytes"
pass "list and remove checks"

# --- Init invalid CPU ---------------------------------------------------
rm -f fun.ini
rm -rf src .opencode build-windows-amd64.bat build-linux-amd64.sh README.md
run_case 1 init --config:cpu=bogus
assert_line err.txt "Error: invalid --config:cpu value (expected scalar, avx2, or avx512)" "init invalid cpu stderr"
assert_no_pattern out.txt "Installed fundamental" "init invalid cpu no installed line"
assert_no_pattern out.txt "Project initialized successfully!" "init invalid cpu no banner"
assert_no_pattern out.txt "Next steps:" "init invalid cpu no next steps"
assert_absent fun.ini "init invalid cpu created manifest"
assert_absent src "init invalid cpu scaffolded files"

cp fixture-sentinel.ini fun.ini
run_case 1 init --config:cpu=bogus
assert_line err.txt "Error: invalid --config:cpu value (expected scalar, avx2, or avx512)" "init sentinel invalid cpu stderr"
assert_no_pattern out.txt "Installed fundamental" "init sentinel no installed line"
assert_no_pattern out.txt "Project initialized successfully!" "init sentinel no banner"
assert_no_pattern out.txt "Next steps:" "init sentinel no next steps"
assert_equal fun.ini fixture-sentinel.ini "init sentinel manifest untouched"
pass "init invalid cpu preserves absent/sentinel manifest"

# --- Focused build integration -----------------------------------------
BUILD_DIR="$WORK/build-project"
mkdir -p "$BUILD_DIR/src" "$BUILD_DIR/vendor/alpha/include" \
    "$BUILD_DIR/vendor/alpha/src" "$BUILD_DIR/vendor/beta/include"
cp "$FUN_SRC" "$BUILD_DIR/fun"
chmod +x "$BUILD_DIR/fun"
cat > "$BUILD_DIR/fun.ini" <<'EOF'
name = my-project
version = 0.1.0
description = My fundamental CLI app
entry = src/main.c
output = app.exe
standard = -nostdlib
flags = -fno-builtin -fno-exceptions
cpu = avx512

; dependencies
alpha = file://alpha
beta = file://beta
EOF
printf 'int mainCRTStartup(void){return 0;}\nvoid _start(void){}\n' > "$BUILD_DIR/src/main.c"
printf 'int alpha_value(void){return 1;}\n' > "$BUILD_DIR/vendor/alpha/src/alpha.c"
printf 'int alpha_h;\n' > "$BUILD_DIR/vendor/alpha/include/alpha.h"
printf 'int beta_h;\n' > "$BUILD_DIR/vendor/beta/include/beta.h"
printf '%s' 'file://alpha' > "$BUILD_DIR/vendor/alpha/.fun-installed"

cd "$BUILD_DIR" || fail "enter build project"
cp fun.ini fun.ini.snapshot
cp vendor/alpha/.fun-installed alpha.marker.snapshot
assert_absent vendor/beta/.fun-installed "beta marker should be absent before build"
run_case 0 build
assert_exists build-linux-amd64.sh "build script not generated"
assert_contains build-linux-amd64.sh "-I vendor/alpha/include" "build script includes alpha include path"
assert_contains build-linux-amd64.sh "-I vendor/beta/include" "build script includes beta include path"
assert_equal fun.ini fun.ini.snapshot "build changed fun.ini"
assert_equal vendor/alpha/.fun-installed alpha.marker.snapshot "build changed alpha marker"
assert_absent vendor/beta/.fun-installed "build created beta marker"
if [ "$(find vendor -name .fun-installed | wc -l)" -ne 1 ]; then
    fail "build created or removed markers"
fi
pass "build preserves manifest and markers and includes vendor paths"

cd "$ORIG_DIR" || fail "leave scratch project"
rm -rf "$WORK"
echo "========================================"
echo "CLI checks complete: $PASS passed, $FAIL failed"
echo "========================================"
exit 0
