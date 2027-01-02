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

assert_no_staging() {
    if [ -e vendor ]; then
        if find vendor -name '.fun-*' ! -name '.fun-installed' -print -quit | grep -q .; then
            fail "$1"
        fi
    fi
}

snapshot_save() {
    TAG="$1"
    rm -rf "snapshot-$TAG.ini" "snapshot-$TAG.ini.absent" "snapshot-$TAG-vendor" "snapshot-$TAG.vendor.absent"
    if [ -e fun.ini ]; then
        cp fun.ini "snapshot-$TAG.ini"
    else
        : > "snapshot-$TAG.ini.absent"
    fi
    if [ -d vendor ]; then
        cp -a vendor "snapshot-$TAG-vendor"
    else
        : > "snapshot-$TAG.vendor.absent"
    fi
}

snapshot_compare() {
    TAG="$1"
    if [ -e "snapshot-$TAG.ini.absent" ]; then
        [ -e fun.ini ] && return 1
    else
        [ -e fun.ini ] || return 1
        cmp -s fun.ini "snapshot-$TAG.ini" || return 1
    fi
    if [ -e "snapshot-$TAG.vendor.absent" ]; then
        [ -e vendor ] && return 1
        return 0
    fi
    [ -d vendor ] || return 1
    before="$(cd "snapshot-$TAG-vendor" && find . -type f | sort)"
    after="$(cd vendor && find . -type f | sort)"
    [ "$before" = "$after" ] || return 1
    while IFS= read -r rel; do
        [ -n "$rel" ] || continue
        cmp -s "snapshot-$TAG-vendor/$rel" "vendor/$rel" || return 1
    done <<< "$before"
    return 0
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

# --- Acceptance: CRLF, invalid values, legacy local, spaces, snapshots -
{
    printf 'name = my-project\r\n'
    printf 'version = 0.1.0\r\n'
    printf 'description = My fundamental CLI app\r\n'
    printf 'entry = src/main.c\r\n'
    printf 'output = app.exe\r\n'
    printf 'standard = -nostdlib\r\n'
    printf 'flags = -fno-builtin -fno-exceptions\r\n'
    printf 'cpu = avx512\r\n'
    printf '\r\n'
    printf '; dependencies\r\n'
} > fixture-crlf-removed.ini
cp fixture-crlf-removed.ini fixture-crlf.ini
printf 'shared = file://shared\r\n' >> fixture-crlf.ini

cp fixture-empty.ini fixture-invalid.ini
printf 'good = file://shared\n' >> fixture-invalid.ini
printf 'bad = not-a-spec\n' >> fixture-invalid.ini

cp fixture-empty.ini fixture-legacy.ini
printf 'localdep = local\n' >> fixture-legacy.ini

printf '%s' 'file://shared' > expected-shared.marker
printf 'shared\tfile\t-\tinstalled\n' > expected-list-one.txt

# Snapshot helper self-check (must run before real failure assertions)
rm -rf vendor
cp fixture-empty.ini fun.ini
snapshot_save snap-self-absent
if ! snapshot_compare snap-self-absent; then
    fail "snapshot self-check absent compare failed"
fi
mkdir -p vendor/selfcheck
printf '%s' 'payload' > vendor/selfcheck/payload.txt
printf '%s' 'marker' > vendor/selfcheck/.fun-installed
if snapshot_compare snap-self-absent; then
    fail "snapshot helper did not detect created vendor directory"
fi
snapshot_save snap-self-present
if ! snapshot_compare snap-self-present; then
    fail "snapshot self-check present compare failed"
fi
printf '%s' 'changed' > vendor/selfcheck/.fun-installed
if snapshot_compare snap-self-present; then
    fail "snapshot helper did not detect changed marker"
fi
rm -rf vendor
pass "snapshot helper self-check detects changes and missing vendor"

# --- (a) explicit CRLF manifest fixtures -------------------------------
rm -rf vendor
cp fixture-crlf-removed.ini fun.ini
run_case 0 add file://shared
assert_line out.txt "Added shared = file://shared" "CRLF add stdout"
assert_empty err.txt "CRLF add stderr empty"
assert_equal fun.ini fixture-crlf.ini "CRLF add manifest bytes"
assert_equal shared/lib.c vendor/shared/lib.c "CRLF add copied tree"
assert_equal vendor/shared/.fun-installed expected-shared.marker "CRLF add marker bytes"

rm -rf vendor
run_case 0 install
assert_line out.txt "Installed shared" "CRLF install stdout"
assert_empty err.txt "CRLF install stderr empty"
assert_equal fun.ini fixture-crlf.ini "CRLF install manifest bytes"
assert_equal shared/lib.c vendor/shared/lib.c "CRLF install copied tree"
assert_equal vendor/shared/.fun-installed expected-shared.marker "CRLF install marker bytes"

run_case 0 list
assert_equal out.txt expected-list-one.txt "CRLF list output bytes"
assert_empty err.txt "CRLF list stderr empty"
assert_equal fun.ini fixture-crlf.ini "CRLF list manifest bytes"

run_case 0 remove shared
assert_line out.txt "Removed shared" "CRLF remove stdout"
assert_empty err.txt "CRLF remove stderr empty"
assert_equal fun.ini fixture-crlf-removed.ini "CRLF remove manifest bytes"
assert_absent vendor/shared "CRLF remove did not remove vendor"
pass "CRLF manifest fixtures preserve exact bytes across add/install/list/remove"

# --- (b) line-numbered invalid dependency value ------------------------
rm -rf vendor
mkdir -p vendor/keep
printf '%s' 'sentinel' > vendor/keep/payload.txt
cp fixture-invalid.ini fun.ini
snapshot_save caseb
run_case 1 install
assert_empty out.txt "invalid dependency install stdout empty"
assert_line err.txt "fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme" "invalid dependency install exact stderr"
if ! snapshot_compare caseb; then
    fail "invalid dependency install changed manifest or vendor"
fi
assert_no_staging "invalid dependency install left staging"
run_case 1 list
assert_empty out.txt "invalid dependency list stdout empty"
assert_line err.txt "fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme" "invalid dependency list exact stderr"
if ! snapshot_compare caseb; then
    fail "invalid dependency list changed manifest or vendor"
fi
assert_no_staging "invalid dependency list left staging"
pass "invalid dependency value reports exact line-numbered diagnostic and preserves state"

# --- (c) legacy bare local rejection ------------------------------------
cp fixture-legacy.ini fun.ini
snapshot_save casec
run_case 1 install
assert_empty out.txt "legacy local install stdout empty"
assert_line err.txt "fun.ini:11: Manifest dependency value is not a valid dependency specification: key 'localdep': value 'local': Dependency specification is missing a URL scheme" "legacy local install exact stderr"
if ! snapshot_compare casec; then
    fail "legacy local install changed manifest or vendor"
fi
run_case 1 list
assert_empty out.txt "legacy local list stdout empty"
assert_line err.txt "fun.ini:11: Manifest dependency value is not a valid dependency specification: key 'localdep': value 'local': Dependency specification is missing a URL scheme" "legacy local list exact stderr"
if ! snapshot_compare casec; then
    fail "legacy local list changed manifest or vendor"
fi
run_case 1 add local
assert_empty out.txt "add local stdout empty"
assert_line err.txt "Error: invalid dependency specification: Dependency specification is missing a URL scheme" "add local exact stderr"
if ! snapshot_compare casec; then
    fail "add local changed manifest or vendor"
fi
assert_no_staging "legacy local rejection left staging"
pass "legacy local rejection reports exact diagnostics and preserves state"

# --- (d) spaces in file paths ------------------------------------------
rm -rf "dir with space" vendor src
mkdir -p "dir with space/shared" src
printf 'int spaced;\n' > "dir with space/shared/lib.c"
cp fixture-empty.ini fun.ini
printf 'int mainCRTStartup(void){return 0;}\nvoid _start(void){}\n' > src/main.c
cp fixture-empty.ini expected-spaced-add.ini
printf 'shared = file://dir with space/shared\n' >> expected-spaced-add.ini
printf '%s' 'file://dir with space/shared' > expected-spaced.marker

run_case 0 add "file://dir with space/shared"
assert_line out.txt "Added shared = file://dir with space/shared" "spaced add stdout"
assert_empty err.txt "spaced add stderr empty"
assert_equal fun.ini expected-spaced-add.ini "spaced add manifest bytes"
assert_equal "dir with space/shared/lib.c" vendor/shared/lib.c "spaced add copied tree"
assert_equal vendor/shared/.fun-installed expected-spaced.marker "spaced add marker bytes"

rm -rf vendor
run_case 0 install
assert_line out.txt "Installed shared" "spaced install stdout"
assert_empty err.txt "spaced install stderr empty"
assert_equal fun.ini expected-spaced-add.ini "spaced install manifest bytes"
assert_equal "dir with space/shared/lib.c" vendor/shared/lib.c "spaced install copied tree"
assert_equal vendor/shared/.fun-installed expected-spaced.marker "spaced install marker bytes"

run_case 0 list
assert_equal out.txt expected-list-one.txt "spaced list output bytes"
assert_empty err.txt "spaced list stderr empty"

run_case 0 build
assert_exists build-linux-amd64.sh "spaced build script missing"
assert_contains build-linux-amd64.sh "-I vendor/shared/include" "spaced build script include path"
assert_equal fun.ini expected-spaced-add.ini "spaced build changed manifest"
assert_equal vendor/shared/.fun-installed expected-spaced.marker "spaced build changed marker"

run_case 0 remove shared
assert_line out.txt "Removed shared" "spaced remove stdout"
assert_empty err.txt "spaced remove stderr empty"
assert_equal fun.ini fixture-empty.ini "spaced remove manifest bytes"
assert_absent vendor/shared "spaced remove did not remove vendor dir"
pass "spaces in file paths work through add/install/list/build/remove"

# --- (e) failure-path preservation -------------------------------------
rm -rf vendor
cp fixture-empty.ini fun.ini
snapshot_save casee-add
run_case 1 add file://missing-dir/shared
assert_empty out.txt "missing source add stdout empty"
if ! snapshot_compare casee-add; then
    fail "missing source add changed manifest or vendor"
fi
assert_no_staging "missing source add left staging"
assert_absent vendor "missing source add created vendor"

run_case 1 add not-a-spec
assert_empty out.txt "invalid spec add stdout empty"
if ! snapshot_compare casee-add; then
    fail "invalid spec add changed manifest or vendor"
fi
assert_no_staging "invalid spec add left staging"

rm -rf vendor
cp fixture-empty.ini fun.ini
printf 'good = file://shared\n' >> fun.ini
run_case 0 install
assert_line out.txt "Installed good" "seed valid dependency stdout"
assert_equal vendor/good/.fun-installed expected-shared.marker "seed valid dependency marker"
printf 'bad = file://missing-dir/other\n' >> fun.ini
snapshot_save casee-install
run_case 1 install
if ! snapshot_compare casee-install; then
    fail "failing install changed manifest or vendor"
fi
assert_no_staging "failing install left staging"
assert_equal vendor/good/.fun-installed expected-shared.marker "failing install changed valid marker"
assert_absent vendor/bad "failing install created missing-source vendor"

rm -rf vendor
mkdir -p vendor/keep
printf '%s' 'sentinel' > vendor/keep/payload.txt
cp fixture-invalid.ini fun.ini
snapshot_save casee-remove
run_case 1 remove good
assert_empty out.txt "invalid manifest remove stdout empty"
assert_line err.txt "fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme" "invalid manifest remove exact stderr"
if ! snapshot_compare casee-remove; then
    fail "failing remove changed manifest or vendor"
fi
assert_no_staging "failing remove left staging"
pass "failure paths preserve manifest and recursive vendor tree"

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
assert_empty out.txt "build success prints no failure message"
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

# --- Build failure reporting via failing gcc wrapper ---------------------
mkdir -p "$WORK/fakebin"
printf '#!/bin/bash\nexit 7\n' > "$WORK/fakebin/gcc"
chmod +x "$WORK/fakebin/gcc"
PATH="$WORK/fakebin:$PATH" ./fun build >out.txt 2>err.txt
RC=$?
if [ "$RC" -ne 7 ]; then
    cat out.txt
    cat err.txt
    fail "build failure 7 exit status"
fi
assert_line out.txt "Build failed with exit code: 7" "build failure 7 message"
assert_no_pattern out.txt "{code}" "build failure 7 no placeholder"
printf '#!/bin/bash\nexit 42\n' > "$WORK/fakebin/gcc"
chmod +x "$WORK/fakebin/gcc"
PATH="$WORK/fakebin:$PATH" ./fun build >out.txt 2>err.txt
RC=$?
if [ "$RC" -ne 42 ]; then
    cat out.txt
    cat err.txt
    fail "build failure 42 exit status"
fi
assert_line out.txt "Build failed with exit code: 42" "build failure 42 message"
pass "build failure prints exact code and returns it"

# --- Version sanitizer tests (generated and committed root scripts) -------
mkdir -p "$WORK/logbin"
cat > "$WORK/logbin/gcc" <<'EOF'
#!/bin/bash
for arg in "$@"; do
    printf '%s\n' "$arg" >> "$GCC_ARGS_LOG"
done
exit 0
EOF
cat > "$WORK/logbin/strip" <<'EOF'
#!/bin/bash
exit 0
EOF
chmod +x "$WORK/logbin/gcc" "$WORK/logbin/strip"

SECRET_TOKEN_VALUE="ghs_SuperSecretToken123"
run_sanitize_case() {
    local name="$1" script="$2" version="$3" fundamental="$4"
    local exp_version="$5" exp_fundamental="$6"
    local d="$WORK/sanitize-$name"
    rm -rf "$d"
    mkdir -p "$d/vendor/fundamental" "$d/build"
    cp "$script" "$d/build-script.sh"
    printf 'version = %s\n' "$version" > "$d/fun.ini"
    printf '%s\n' "$fundamental" > "$d/vendor/fundamental/VERSION"
    cp "$d/vendor/fundamental/VERSION" "$d/expected-version.bin"
    local log="$d/gcc-args.log"
    : > "$log"
    (cd "$d" && SECRET="$SECRET_TOKEN_VALUE" GCC_ARGS_LOG="$log" \
        PATH="$WORK/logbin:$PATH" bash ./build-script.sh) \
        >"$d/out.log" 2>&1 || {
            cat "$d/out.log"
            fail "sanitizer $name failed to run"
        }
    if [ -e "$d/pwn.txt" ]; then
        fail "sanitizer $name executed injected command"
    fi
    if grep -F -- "$SECRET_TOKEN_VALUE" "$log" >/dev/null; then
        cat "$log"
        fail "sanitizer $name leaked environment value into gcc args"
    fi
    grep -Fx -- "-DFUN_VERSION_STRING=\"$exp_version\"" "$log" >/dev/null || {
        cat "$log"
        fail "sanitizer $name version define"
    }
    grep -Fx -- "-DFUN_FUNDAMENTAL_VERSION_STRING=\"$exp_fundamental\"" "$log" >/dev/null || {
        cat "$log"
        fail "sanitizer $name fundamental define"
    }
    cmp -s "$d/vendor/fundamental/VERSION" "$d/expected-version.bin" \
        || fail "sanitizer $name modified VERSION file bytes"
}

run_sanitize_case gen-malicious "$BUILD_DIR/build-linux-amd64.sh" \
    'x"&whoami>pwn.txt&' 'x"&whoami>pwn.txt&' unknown unknown
run_sanitize_case gen-env-placeholder "$BUILD_DIR/build-linux-amd64.sh" \
    '!SECRET!' '!SECRET!' unknown unknown
run_sanitize_case gen-space "$BUILD_DIR/build-linux-amd64.sh" \
    'a b' 'a b' unknown unknown
run_sanitize_case gen-bang "$BUILD_DIR/build-linux-amd64.sh" \
    'a!b' 'a!b' unknown unknown
run_sanitize_case gen-safe-rc "$BUILD_DIR/build-linux-amd64.sh" \
    '1.2.3-rc.1+build' 'v0.3.1' '1.2.3-rc.1+build' 'v0.3.1'
run_sanitize_case gen-safe-commit "$BUILD_DIR/build-linux-amd64.sh" \
    'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1' \
    'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1'
run_sanitize_case gen-quoted-version "$BUILD_DIR/build-linux-amd64.sh" \
    '0.3.4' '"v0.3.1"' '0.3.4' unknown
run_sanitize_case gen-quoted-ini "$BUILD_DIR/build-linux-amd64.sh" \
    '"0.3.4"' 'v0.3.1' '0.3.4' 'v0.3.1'
run_sanitize_case root-malicious "$ORIG_DIR/../../build-linux-amd64.sh" \
    'x"&whoami>pwn.txt&' 'x"&whoami>pwn.txt&' unknown unknown
run_sanitize_case root-env-placeholder "$ORIG_DIR/../../build-linux-amd64.sh" \
    '!SECRET!' '!SECRET!' unknown unknown
run_sanitize_case root-space "$ORIG_DIR/../../build-linux-amd64.sh" \
    'a b' 'a b' unknown unknown
run_sanitize_case root-bang "$ORIG_DIR/../../build-linux-amd64.sh" \
    'a!b' 'a!b' unknown unknown
run_sanitize_case root-safe-rc "$ORIG_DIR/../../build-linux-amd64.sh" \
    '1.2.3-rc.1+build' 'v0.3.1' '1.2.3-rc.1+build' 'v0.3.1'
run_sanitize_case root-safe-commit "$ORIG_DIR/../../build-linux-amd64.sh" \
    'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1' \
    'v0.3.1' 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1'
run_sanitize_case root-quoted-version "$ORIG_DIR/../../build-linux-amd64.sh" \
    '0.3.4' '"v0.3.1"' '0.3.4' unknown
run_sanitize_case root-quoted-ini "$ORIG_DIR/../../build-linux-amd64.sh" \
    '"0.3.4"' 'v0.3.1' '0.3.4' 'v0.3.1'
pass "generated and root scripts sanitize version values without execution"

cd "$ORIG_DIR" || fail "leave scratch project"
rm -rf "$WORK"
echo "========================================"
echo "CLI checks complete: $PASS passed, $FAIL failed"
echo "========================================"
exit 0
