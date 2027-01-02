@ECHO OFF
REM Offline CLI checks for dependency commands - Windows AMD64
REM Run from: tests\dependency-commands\

setlocal

set ORIG_DIR=%~dp0
set WORK=%ORIG_DIR%cli-work
set FUN_SRC=%ORIG_DIR%..\..\build\fun-windows-amd64.exe
set PASS=0
set FAIL=0

if not exist "%FUN_SRC%" (
    echo [FAIL] missing built binary %FUN_SRC%
    exit /b 1
)
if exist "%WORK%" rmdir /s /q "%WORK%"
mkdir "%WORK%"
copy /Y "%FUN_SRC%" "%WORK%\fun.exe" >nul || (
    echo [FAIL] copy fun binary
    exit /b 1
)
echo [PASS] fun binary copied to scratch project
set /a PASS+=1
cd /d "%WORK%"
set FUN_EXE=%WORK%\fun.exe

REM --- Fixture files (CRLF flat manifests) --------------------------------
(
echo name = my-project
echo version = 0.1.0
echo description = My fundamental CLI app
echo entry = src/main.c
echo output = app.exe
echo standard = -nostdlib
echo flags = -fno-builtin -fno-exceptions
echo cpu = avx512
echo.
echo ; dependencies
) > fixture-empty.ini

copy /Y fixture-empty.ini fixture-deps.ini >nul
echo shared = file://shared>>fixture-deps.ini
echo other = file://other>>fixture-deps.ini

copy /Y fixture-empty.ini fixture-removed.ini >nul
echo other = file://other>>fixture-removed.ini

echo SENTINEL>fixture-sentinel.ini

mkdir shared
mkdir other
echo int shared;>shared\lib.c
echo int other;>other\lib.c

REM --- Wrong argument counts for all five commands ------------------------
copy /Y fixture-empty.ini fun.ini >nul

call :run_expect 1 add
call :assert_empty out.txt "add usage stdout should be empty"
set "EXPECTED=Error: usage: fun add <spec>"
call :assert_out err.txt "add usage stderr line"
call :assert_equal fun.ini fixture-empty.ini "add usage must not change manifest"

call :run_expect 1 install extra
call :assert_empty out.txt "install usage stdout should be empty"
set "EXPECTED=Error: usage: fun install"
call :assert_out err.txt "install usage stderr line"
call :assert_equal fun.ini fixture-empty.ini "install usage must not change manifest"

call :run_expect 1 remove
call :assert_empty out.txt "remove usage stdout should be empty"
set "EXPECTED=Error: usage: fun remove <name>"
call :assert_out err.txt "remove usage stderr line"
call :assert_equal fun.ini fixture-empty.ini "remove usage must not change manifest"

call :run_expect 1 remove a b
call :assert_empty out.txt "remove too many stdout should be empty"
set "EXPECTED=Error: usage: fun remove <name>"
call :assert_out err.txt "remove too many stderr line"
call :assert_equal fun.ini fixture-empty.ini "remove too many unchanged manifest"

call :run_expect 1 list extra
call :assert_empty out.txt "list usage stdout should be empty"
set "EXPECTED=Error: usage: fun list"
call :assert_out err.txt "list usage stderr line"
call :assert_equal fun.ini fixture-empty.ini "list usage must not change manifest"

call :run_expect 1 update onlyname
call :assert_empty out.txt "update one operand stdout should be empty"
set "EXPECTED=Error: usage: fun update [<name> <reference>]"
call :assert_out err.txt "update one operand stderr line"
call :assert_equal fun.ini fixture-empty.ini "update one operand unchanged manifest"

call :run_expect 1 update a b c
call :assert_empty out.txt "update three operands stdout should be empty"
set "EXPECTED=Error: usage: fun update [<name> <reference>]"
call :assert_out err.txt "update three operands stderr line"
call :assert_equal fun.ini fixture-empty.ini "update three operands unchanged manifest"
echo [PASS] wrong argument counts report exact usage errors
set /a PASS+=1

REM --- Invalid spec/name, missing target, empty install -------------------
copy /Y fixture-empty.ini fun.ini >nul

call :run_expect 1 add not-a-spec
call :assert_empty out.txt "invalid spec stdout empty"
set "EXPECTED=Error: invalid dependency specification: Dependency specification is missing a URL scheme"
call :assert_out err.txt "invalid spec stderr line"
call :assert_equal fun.ini fixture-empty.ini "invalid spec unchanged manifest"
call :assert_absent vendor "invalid spec created vendor"

call :run_expect 1 remove .fun-x
call :assert_empty out.txt "invalid name stdout empty"
set "EXPECTED=Error: Manifest dependency name is invalid"
call :assert_out err.txt "invalid name fixed stderr line"
call :assert_equal fun.ini fixture-empty.ini "invalid name unchanged manifest"

call :run_expect 0 remove ghost
call :assert_empty out.txt "ghost remove stdout empty"
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-ghost.txt', ('Warning: dependency ''ghost'' is not in the manifest' + [char]10) + ('Warning: vendor directory for ''ghost'' is absent' + [char]10))" || goto :fail
call :assert_equal err.txt expected-ghost.txt "ghost remove warnings"
call :assert_equal fun.ini fixture-empty.ini "ghost remove manifest unchanged"

call :run_expect 0 install
call :assert_empty out.txt "empty install stdout empty"
call :assert_empty err.txt "empty install stderr empty"
call :assert_equal fun.ini fixture-empty.ini "empty install manifest unchanged"

del fun.ini
call :run_expect 1 add file://shared
set "EXPECTED=fun.ini: Manifest file fun.ini was not found"
call :assert_out err.txt "missing manifest diagnostic"
call :assert_absent fun.ini "missing manifest add created manifest"
echo [PASS] invalid input and empty install checks
set /a PASS+=1

REM --- Add, duplicate, install, marker/manifest bytes --------------------
copy /Y fixture-empty.ini fun.ini >nul
copy /Y fixture-empty.ini expected-add.ini >nul
echo shared = file://shared>>expected-add.ini
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-shared.marker','file://shared')" || goto :fail

call :run_expect 0 add file://shared
set "EXPECTED=Added shared = file://shared"
call :assert_out out.txt "add file stdout"
call :assert_empty err.txt "add file stderr empty"
call :assert_equal fun.ini expected-add.ini "add file manifest bytes"
call :assert_equal shared\lib.c vendor\shared\lib.c "add file copied tree"
call :assert_equal vendor\shared\.fun-installed expected-shared.marker "add file marker bytes"

call :run_expect 1 add file://shared
call :assert_empty out.txt "duplicate add stdout empty"
set "EXPECTED=fun.ini: Dependency already exists in the manifest: key 'shared'"
call :assert_out err.txt "duplicate add diagnostic"
call :assert_equal fun.ini expected-add.ini "duplicate add manifest bytes"

if exist vendor rmdir /s /q vendor
call :run_expect 0 install
set "EXPECTED=Installed shared"
call :assert_out out.txt "install recorded stdout"
call :assert_empty err.txt "install recorded stderr empty"
call :assert_equal fun.ini expected-add.ini "install recorded manifest bytes"
call :assert_equal vendor\shared\.fun-installed expected-shared.marker "install recorded marker bytes"
echo [PASS] add, duplicate, install bytes and markers
set /a PASS+=1

REM --- List and remove with known dependencies ---------------------------
copy /Y fixture-deps.ini fun.ini >nul
if exist vendor rmdir /s /q vendor
mkdir vendor\shared
mkdir vendor\other
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\shared\.fun-installed','file://shared')" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\other\.fun-installed','file://other')" || goto :fail

call :run_expect 0 list
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-list.txt', ('shared' + [char]9 + 'file' + [char]9 + '-' + [char]9 + 'installed' + [char]10) + ('other' + [char]9 + 'file' + [char]9 + '-' + [char]9 + 'installed' + [char]10))" || goto :fail
call :assert_equal out.txt expected-list.txt "list rows bytes"
call :assert_empty err.txt "list stderr empty"
call :assert_equal fun.ini fixture-deps.ini "list manifest bytes"

call :run_expect 1 update shared v1
call :assert_empty out.txt "named file update stdout empty"
set "EXPECTED=Error: cannot re-pin file dependency 'shared'"
call :assert_out err.txt "named file update rejected"
call :assert_equal fun.ini fixture-deps.ini "named file update manifest unchanged"

call :run_expect 0 update
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-skip.txt', ('Skipped shared (file)' + [char]10) + ('Skipped other (file)' + [char]10))" || goto :fail
call :assert_equal out.txt expected-skip.txt "no-arg update skip lines"
call :assert_empty err.txt "no-arg update stderr empty"
call :assert_equal fun.ini fixture-deps.ini "no-arg update manifest unchanged"

call :run_expect 0 remove shared
set "EXPECTED=Removed shared"
call :assert_out out.txt "remove shared stdout"
call :assert_empty err.txt "remove shared stderr empty"
call :assert_equal fun.ini fixture-removed.ini "remove shared manifest bytes"
call :assert_absent vendor\shared "remove shared did not remove vendor dir"
call :assert_exists vendor\other\.fun-installed "remove shared touched other vendor"

call :run_expect 0 list
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-list2.txt', ('other' + [char]9 + 'file' + [char]9 + '-' + [char]9 + 'installed' + [char]10))" || goto :fail
call :assert_equal out.txt expected-list2.txt "list remaining row bytes"
call :assert_equal fun.ini fixture-removed.ini "list after remove manifest bytes"
echo [PASS] list and remove checks
set /a PASS+=1

REM --- Init invalid CPU ---------------------------------------------------
if exist fun.ini del fun.ini
if exist src rmdir /s /q src
if exist .opencode rmdir /s /q .opencode
if exist build-windows-amd64.bat del build-windows-amd64.bat
if exist build-linux-amd64.sh del build-linux-amd64.sh
if exist README.md del README.md

"%FUN_EXE%" init --config:cpu=bogus >out.txt 2>err.txt
set RC=%ERRORLEVEL%
if not "%RC%"=="1" (
    echo [FAIL] init invalid cpu exit %RC%
    type out.txt
    type err.txt
    set FAIL_MSG=unexpected exit status
    goto :fail
)
set "EXPECTED=Error: invalid --config:cpu value (expected scalar, avx2, or avx512)"
call :assert_out err.txt "init invalid cpu stderr"
call :assert_empty out.txt "init invalid cpu stdout empty"
call :assert_absent fun.ini "init invalid cpu created manifest"
call :assert_absent src "init invalid cpu scaffolded files"

copy /Y fixture-sentinel.ini fun.ini >nul
"%FUN_EXE%" init --config:cpu=bogus >out.txt 2>err.txt
set RC=%ERRORLEVEL%
if not "%RC%"=="1" (
    echo [FAIL] init sentinel invalid cpu exit %RC%
    type out.txt
    type err.txt
    set FAIL_MSG=unexpected exit status
    goto :fail
)
set "EXPECTED=Error: invalid --config:cpu value (expected scalar, avx2, or avx512)"
call :assert_out err.txt "init sentinel invalid cpu stderr"
call :assert_empty out.txt "init sentinel invalid cpu stdout empty"
call :assert_equal fun.ini fixture-sentinel.ini "init sentinel manifest untouched"
echo [PASS] init invalid cpu preserves absent/sentinel manifest
set /a PASS+=1

REM --- Acceptance: CRLF, invalid values, legacy local, spaces, snapshots -
copy /Y fixture-empty.ini fixture-crlf-removed.ini >nul
copy /Y fixture-crlf-removed.ini fixture-crlf.ini >nul
echo shared = file://shared>>fixture-crlf.ini

copy /Y fixture-empty.ini fixture-invalid.ini >nul
echo good = file://shared>>fixture-invalid.ini
echo bad = not-a-spec>>fixture-invalid.ini

copy /Y fixture-empty.ini fixture-legacy.ini >nul
echo localdep = local>>fixture-legacy.ini

powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-shared.marker','file://shared')" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-list-one.txt', ('shared' + [char]9 + 'file' + [char]9 + '-' + [char]9 + 'installed' + [char]10))" || goto :fail

REM Snapshot helper self-check (must run before real failure assertions)
if exist vendor rmdir /s /q vendor
copy /Y fixture-empty.ini fun.ini >nul
call :snapshot_save snap-self-absent
if errorlevel 1 (
    set FAIL_MSG=snapshot self-check save absent failed
    goto :fail
)
call :snapshot_compare snap-self-absent
if errorlevel 1 (
    set FAIL_MSG=snapshot self-check absent compare failed
    goto :fail
)
mkdir vendor\selfcheck >nul 2>nul
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\selfcheck\payload.txt','payload')" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\selfcheck\.fun-installed','marker')" || goto :fail
call :snapshot_compare snap-self-absent
if not errorlevel 1 (
    set FAIL_MSG=snapshot helper did not detect created vendor directory
    goto :fail
)
call :snapshot_save snap-self-present
if errorlevel 1 (
    set FAIL_MSG=snapshot self-check save present failed
    goto :fail
)
call :snapshot_compare snap-self-present
if errorlevel 1 (
    set FAIL_MSG=snapshot self-check present compare failed
    goto :fail
)
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\selfcheck\.fun-installed','changed')" || goto :fail
call :snapshot_compare snap-self-present
if not errorlevel 1 (
    set FAIL_MSG=snapshot helper did not detect changed marker
    goto :fail
)
if exist vendor rmdir /s /q vendor
echo [PASS] snapshot helper self-check detects changes and missing vendor
set /a PASS+=1

REM --- (a) explicit CRLF manifest fixtures -------------------------------
if exist vendor rmdir /s /q vendor
copy /Y fixture-crlf-removed.ini fun.ini >nul
call :run_expect 0 add file://shared
set "EXPECTED=Added shared = file://shared"
call :assert_out out.txt "CRLF add stdout" 
call :assert_empty err.txt "CRLF add stderr empty"
call :assert_equal fun.ini fixture-crlf.ini "CRLF add manifest bytes"
call :assert_equal shared\lib.c vendor\shared\lib.c "CRLF add copied tree"
call :assert_equal vendor\shared\.fun-installed expected-shared.marker "CRLF add marker bytes"

if exist vendor rmdir /s /q vendor
call :run_expect 0 install
set "EXPECTED=Installed shared"
call :assert_out out.txt "CRLF install stdout"
call :assert_empty err.txt "CRLF install stderr empty"
call :assert_equal fun.ini fixture-crlf.ini "CRLF install manifest bytes"
call :assert_equal shared\lib.c vendor\shared\lib.c "CRLF install copied tree"
call :assert_equal vendor\shared\.fun-installed expected-shared.marker "CRLF install marker bytes"

call :run_expect 0 list
call :assert_equal out.txt expected-list-one.txt "CRLF list output bytes"
call :assert_empty err.txt "CRLF list stderr empty"
call :assert_equal fun.ini fixture-crlf.ini "CRLF list manifest bytes"

call :run_expect 0 remove shared
set "EXPECTED=Removed shared"
call :assert_out out.txt "CRLF remove stdout"
call :assert_empty err.txt "CRLF remove stderr empty"
call :assert_equal fun.ini fixture-crlf-removed.ini "CRLF remove manifest bytes"
call :assert_absent vendor\shared "CRLF remove did not remove vendor"
echo [PASS] CRLF manifest fixtures preserve exact bytes across add/install/list/remove
set /a PASS+=1

REM --- (b) line-numbered invalid dependency value ------------------------
if exist vendor rmdir /s /q vendor
mkdir vendor\keep >nul 2>nul
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\keep\payload.txt','sentinel')" || goto :fail
copy /Y fixture-invalid.ini fun.ini >nul
call :snapshot_save caseb
if errorlevel 1 (
    set FAIL_MSG=invalid dependency snapshot save failed
    goto :fail
)
call :run_expect 1 install
call :assert_empty out.txt "invalid dependency install stdout empty"
set "EXPECTED=fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme"
call :assert_out err.txt "invalid dependency install exact stderr"
call :snapshot_compare caseb
if errorlevel 1 (
    set FAIL_MSG=invalid dependency install changed manifest or vendor
    goto :fail
)
call :assert_no_staging "invalid dependency install left staging"
call :run_expect 1 list
call :assert_empty out.txt "invalid dependency list stdout empty"
call :assert_out err.txt "invalid dependency list exact stderr"
call :snapshot_compare caseb
if errorlevel 1 (
    set FAIL_MSG=invalid dependency list changed manifest or vendor
    goto :fail
)
call :assert_no_staging "invalid dependency list left staging"
echo [PASS] invalid dependency value reports exact line-numbered diagnostic and preserves state
set /a PASS+=1

REM --- (c) legacy bare local rejection ------------------------------------
copy /Y fixture-legacy.ini fun.ini >nul
call :snapshot_save casec
if errorlevel 1 (
    set FAIL_MSG=legacy local snapshot save failed
    goto :fail
)
call :run_expect 1 install
call :assert_empty out.txt "legacy local install stdout empty"
set "EXPECTED=fun.ini:11: Manifest dependency value is not a valid dependency specification: key 'localdep': value 'local': Dependency specification is missing a URL scheme"
call :assert_out err.txt "legacy local install exact stderr"
call :snapshot_compare casec
if errorlevel 1 (
    set FAIL_MSG=legacy local install changed manifest or vendor
    goto :fail
)
call :run_expect 1 list
call :assert_empty out.txt "legacy local list stdout empty"
call :assert_out err.txt "legacy local list exact stderr"
call :snapshot_compare casec
if errorlevel 1 (
    set FAIL_MSG=legacy local list changed manifest or vendor
    goto :fail
)
call :run_expect 1 add local
call :assert_empty out.txt "add local stdout empty"
set "EXPECTED=Error: invalid dependency specification: Dependency specification is missing a URL scheme"
call :assert_out err.txt "add local exact stderr"
call :snapshot_compare casec
if errorlevel 1 (
    set FAIL_MSG=add local changed manifest or vendor
    goto :fail
)
call :assert_no_staging "legacy local rejection left staging"
echo [PASS] legacy local rejection reports exact diagnostics and preserves state
set /a PASS+=1

REM --- (d) spaces in file paths ------------------------------------------
if exist "dir with space" rmdir /s /q "dir with space"
mkdir "dir with space\shared" >nul 2>nul
powershell -NoProfile -Command "[IO.File]::WriteAllText('dir with space\shared\lib.c','int spaced;' + [char]10)" || goto :fail
if exist vendor rmdir /s /q vendor
if exist src rmdir /s /q src
mkdir src >nul 2>nul
copy /Y fixture-empty.ini fun.ini >nul
powershell -NoProfile -Command "[IO.File]::WriteAllText('src\main.c','int mainCRTStartup(void){return 0;}' + [char]10 + 'void _start(void){}' + [char]10)" || goto :fail
copy /Y fixture-empty.ini expected-spaced-add.ini >nul
echo shared = file://dir with space/shared>>expected-spaced-add.ini
powershell -NoProfile -Command "[IO.File]::WriteAllText('expected-spaced.marker','file://dir with space/shared')" || goto :fail

call :run_expect 0 add "file://dir with space/shared"
set "EXPECTED=Added shared = file://dir with space/shared"
call :assert_out out.txt "spaced add stdout"
call :assert_empty err.txt "spaced add stderr empty"
call :assert_equal fun.ini expected-spaced-add.ini "spaced add manifest bytes"
call :assert_equal "dir with space\shared\lib.c" "vendor\shared\lib.c" "spaced add copied tree"
call :assert_equal "vendor\shared\.fun-installed" expected-spaced.marker "spaced add marker bytes"

if exist vendor rmdir /s /q vendor
call :run_expect 0 install
set "EXPECTED=Installed shared"
call :assert_out out.txt "spaced install stdout"
call :assert_empty err.txt "spaced install stderr empty"
call :assert_equal fun.ini expected-spaced-add.ini "spaced install manifest bytes"
call :assert_equal "dir with space\shared\lib.c" "vendor\shared\lib.c" "spaced install copied tree"
call :assert_equal "vendor\shared\.fun-installed" expected-spaced.marker "spaced install marker bytes"

call :run_expect 0 list
call :assert_equal out.txt expected-list-one.txt "spaced list output bytes"
call :assert_empty err.txt "spaced list stderr empty"

call :run_expect 0 build
call :assert_exists build-windows-amd64.bat "spaced build script missing"
call :assert_contains build-windows-amd64.bat "-I vendor/shared/include" "spaced build script include path"
call :assert_equal fun.ini expected-spaced-add.ini "spaced build changed manifest"
call :assert_equal "vendor\shared\.fun-installed" expected-spaced.marker "spaced build changed marker"

call :run_expect 0 remove shared
set "EXPECTED=Removed shared"
call :assert_out out.txt "spaced remove stdout"
call :assert_empty err.txt "spaced remove stderr empty"
call :assert_equal fun.ini fixture-empty.ini "spaced remove manifest bytes"
call :assert_absent vendor\shared "spaced remove did not remove vendor dir"
echo [PASS] spaces in file paths work through add/install/list/build/remove
set /a PASS+=1

REM --- (e) failure-path preservation -------------------------------------
if exist vendor rmdir /s /q vendor
copy /Y fixture-empty.ini fun.ini >nul
call :snapshot_save casee-add
if errorlevel 1 (
    set FAIL_MSG=failure preservation add snapshot save failed
    goto :fail
)
call :run_expect 1 add file://missing-dir/shared
call :assert_empty out.txt "missing source add stdout empty"
call :snapshot_compare casee-add
if errorlevel 1 (
    set FAIL_MSG=missing source add changed manifest or vendor
    goto :fail
)
call :assert_no_staging "missing source add left staging"
call :assert_absent vendor "missing source add created vendor"

call :run_expect 1 add not-a-spec
call :assert_empty out.txt "invalid spec add stdout empty"
call :snapshot_compare casee-add
if errorlevel 1 (
    set FAIL_MSG=invalid spec add changed manifest or vendor
    goto :fail
)
call :assert_no_staging "invalid spec add left staging"

if exist vendor rmdir /s /q vendor
copy /Y fixture-empty.ini fun.ini >nul
echo good = file://shared>>fun.ini
call :run_expect 0 install
set "EXPECTED=Installed good"
call :assert_out out.txt "seed valid dependency stdout"
call :assert_equal "vendor\good\.fun-installed" expected-shared.marker "seed valid dependency marker"
echo bad = file://missing-dir/other>>fun.ini
call :snapshot_save casee-install
if errorlevel 1 (
    set FAIL_MSG=failure preservation install snapshot save failed
    goto :fail
)
call :run_expect 1 install
call :snapshot_compare casee-install
if errorlevel 1 (
    set FAIL_MSG=failing install changed manifest or vendor
    goto :fail
)
call :assert_no_staging "failing install left staging"
call :assert_equal "vendor\good\.fun-installed" expected-shared.marker "failing install changed valid marker"
call :assert_absent vendor\bad "failing install created missing-source vendor"

if exist vendor rmdir /s /q vendor
mkdir vendor\keep >nul 2>nul
powershell -NoProfile -Command "[IO.File]::WriteAllText('vendor\keep\payload.txt','sentinel')" || goto :fail
copy /Y fixture-invalid.ini fun.ini >nul
call :snapshot_save casee-remove
if errorlevel 1 (
    set FAIL_MSG=failure preservation remove snapshot save failed
    goto :fail
)
call :run_expect 1 remove good
call :assert_empty out.txt "invalid manifest remove stdout empty"
set "EXPECTED=fun.ini:12: Manifest dependency value is not a valid dependency specification: key 'bad': value 'not-a-spec': Dependency specification is missing a URL scheme"
call :assert_out err.txt "invalid manifest remove exact stderr"
call :snapshot_compare casee-remove
if errorlevel 1 (
    set FAIL_MSG=failing remove changed manifest or vendor
    goto :fail
)
call :assert_no_staging "failing remove left staging"
echo [PASS] failure paths preserve manifest and recursive vendor tree
set /a PASS+=1

REM --- Focused build integration -----------------------------------------
set BUILD_DIR=%WORK%\build-project
mkdir "%BUILD_DIR%\src"
mkdir "%BUILD_DIR%\vendor\alpha\include"
mkdir "%BUILD_DIR%\vendor\alpha\src"
mkdir "%BUILD_DIR%\vendor\beta\include"
copy /Y "%FUN_SRC%" "%BUILD_DIR%\fun.exe" >nul || goto :fail
(
echo name = my-project
echo version = 0.1.0
echo description = My fundamental CLI app
echo entry = src/main.c
echo output = app.exe
echo standard = -nostdlib
echo flags = -fno-builtin -fno-exceptions
echo cpu = avx512
echo.
echo ; dependencies
echo alpha = file://alpha
echo beta = file://beta
) > "%BUILD_DIR%\fun.ini"
powershell -NoProfile -Command "[IO.File]::WriteAllText('%BUILD_DIR%\src\main.c','int mainCRTStartup(void){return 0;}' + [char]10 + 'void _start(void){}' + [char]10)" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('%BUILD_DIR%\vendor\alpha\src\alpha.c','int alpha_value(void){return 1;}' + [char]10)" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('%BUILD_DIR%\vendor\alpha\include\alpha.h','int alpha_h;' + [char]10)" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('%BUILD_DIR%\vendor\beta\include\beta.h','int beta_h;' + [char]10)" || goto :fail
powershell -NoProfile -Command "[IO.File]::WriteAllText('%BUILD_DIR%\vendor\alpha\.fun-installed','file://alpha')" || goto :fail

cd /d "%BUILD_DIR%"
set FUN_EXE=%BUILD_DIR%\fun.exe
copy /Y fun.ini fun.ini.snapshot >nul
copy /Y vendor\alpha\.fun-installed alpha.marker.snapshot >nul
call :assert_absent vendor\beta\.fun-installed "beta marker should be absent before build"
call :run_expect 0 build
call :assert_empty out.txt "build success prints no failure message"
call :assert_exists build-windows-amd64.bat "build script not generated"
call :assert_contains build-windows-amd64.bat "-I vendor/alpha/include" "build script includes alpha include path"
call :assert_contains build-windows-amd64.bat "-I vendor/beta/include" "build script includes beta include path"
call :assert_equal fun.ini fun.ini.snapshot "build changed fun.ini"
call :assert_equal vendor\alpha\.fun-installed alpha.marker.snapshot "build changed alpha marker"
call :assert_absent vendor\beta\.fun-installed "build created beta marker"
powershell -NoProfile -Command "$n=(Get-ChildItem -Recurse -Force -File 'vendor' | Where-Object { $_.Name -eq '.fun-installed' }).Count; if ($n -ne 1) { exit 1 }" || (
    set FAIL_MSG=build created or removed markers
    goto :fail
)
echo [PASS] build preserves manifest and markers and includes vendor paths
set /a PASS+=1

REM --- Build failure reporting via failing gcc wrapper --------------------
mkdir "%WORK%\fakebin" >nul 2>nul
(
echo @echo off
echo exit /b 7
) > "%WORK%\fakebin\gcc.bat"
set "OLD_PATH=%PATH%"
set "PATH=%WORK%\fakebin;%PATH%"
call :run_expect 7 build
set "EXPECTED=Build failed with exit code: 7"
call :assert_out out.txt "build failure 7 message"
call :assert_no_pattern out.txt "{code}" "build failure 7 no placeholder"
(
echo @echo off
echo exit /b 42
) > "%WORK%\fakebin\gcc.bat"
call :run_expect 42 build
set "EXPECTED=Build failed with exit code: 42"
call :assert_out out.txt "build failure 42 message"
set "PATH=%OLD_PATH%"
echo [PASS] build failure prints exact code and returns it
set /a PASS+=1

REM --- Version sanitizer tests (generated and committed root scripts) -------
if not exist "%WORK%\logbin" mkdir "%WORK%\logbin" >nul 2>nul
powershell -NoProfile -Command "$q=[char]34; $lines=@('#include <stdio.h>','#include <stdlib.h>','int main(int argc, char **argv) {',('    const char *p = getenv(' + $q + 'GCC_ARGS_LOG' + $q + ');'),'    if (p != 0) {',('        FILE *f = fopen(p, ' + $q + 'a' + $q + ');'),'        if (f != 0) {','            for (int i = 1; i < argc; i++) {','                fputs(argv[i], f);','                fputc(10, f);','            }','            fclose(f);','        }','    }','    return 0;','}'); [IO.File]::WriteAllText('%WORK%\logbin\fake_gcc.c', ($lines -join [char]10))"
if errorlevel 1 (
    set FAIL_MSG=sanitizer fake gcc source setup
    goto :fail
)
gcc -o "%WORK%\logbin\gcc.exe" "%WORK%\logbin\fake_gcc.c"
if errorlevel 1 (
    set FAIL_MSG=sanitizer fake gcc compile
    goto :fail
)
copy /Y "%WORK%\logbin\gcc.exe" "%WORK%\logbin\strip.exe" >nul
if errorlevel 1 (
    set FAIL_MSG=sanitizer fake strip setup
    goto :fail
)
set "OLD_PATH=%PATH%"
set "PATH=%WORK%\logbin;%PATH%"
set "SECRET=ghs_SuperSecretToken123"
call :run_sanitizer gen-malicious "%BUILD_DIR%\build-windows-amd64.bat" "__MALICIOUS__" "__MALICIOUS__" "unknown" "unknown"
call :run_sanitizer gen-env-placeholder "%BUILD_DIR%\build-windows-amd64.bat" "!SECRET!" "!SECRET!" "unknown" "unknown"
call :run_sanitizer gen-space "%BUILD_DIR%\build-windows-amd64.bat" "a b" "a b" "unknown" "unknown"
call :run_sanitizer gen-bang "%BUILD_DIR%\build-windows-amd64.bat" "a!b" "a!b" "unknown" "unknown"
call :run_sanitizer gen-safe-rc "%BUILD_DIR%\build-windows-amd64.bat" "1.2.3-rc.1+build" "v0.3.1" "1.2.3-rc.1+build" "v0.3.1"
call :run_sanitizer gen-safe-commit "%BUILD_DIR%\build-windows-amd64.bat" "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1" "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1"
call :run_sanitizer gen-quoted-version "%BUILD_DIR%\build-windows-amd64.bat" "0.3.4" "__Q__v0.3.1__Q__" "0.3.4" "unknown"
call :run_sanitizer gen-quoted-ini "%BUILD_DIR%\build-windows-amd64.bat" "__Q__0.3.4__Q__" "v0.3.1" "0.3.4" "v0.3.1"
call :run_sanitizer root-malicious "%ORIG_DIR%..\..\build-windows-amd64.bat" "__MALICIOUS__" "__MALICIOUS__" "unknown" "unknown"
call :run_sanitizer root-env-placeholder "%ORIG_DIR%..\..\build-windows-amd64.bat" "!SECRET!" "!SECRET!" "unknown" "unknown"
call :run_sanitizer root-space "%ORIG_DIR%..\..\build-windows-amd64.bat" "a b" "a b" "unknown" "unknown"
call :run_sanitizer root-bang "%ORIG_DIR%..\..\build-windows-amd64.bat" "a!b" "a!b" "unknown" "unknown"
call :run_sanitizer root-safe-rc "%ORIG_DIR%..\..\build-windows-amd64.bat" "1.2.3-rc.1+build" "v0.3.1" "1.2.3-rc.1+build" "v0.3.1"
call :run_sanitizer root-safe-commit "%ORIG_DIR%..\..\build-windows-amd64.bat" "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1" "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1"
call :run_sanitizer root-quoted-version "%ORIG_DIR%..\..\build-windows-amd64.bat" "0.3.4" "__Q__v0.3.1__Q__" "0.3.4" "unknown"
call :run_sanitizer root-quoted-ini "%ORIG_DIR%..\..\build-windows-amd64.bat" "__Q__0.3.4__Q__" "v0.3.1" "0.3.4" "v0.3.1"
set "SECRET="
set "PATH=%OLD_PATH%"
echo [PASS] generated and root scripts sanitize version values without execution
set /a PASS+=1

cd /d "%ORIG_DIR%"
if exist "%WORK%" rmdir /s /q "%WORK%"
echo ========================================
echo CLI checks complete: %PASS% passed, %FAIL% failed
echo ========================================
exit /b 0

:run_sanitizer
set "SAN_NAME=%~1"
set "SAN_SCRIPT=%~2"
set "SAN_VERSION=%~3"
set "SAN_FUNDAMENTAL=%~4"
set "SAN_EXP_V=%~5"
set "SAN_EXP_F=%~6"
set "SAN_DIR=%WORK%\sanitize-%SAN_NAME%"
if exist "%SAN_DIR%" rmdir /s /q "%SAN_DIR%"
mkdir "%SAN_DIR%\vendor\fundamental" >nul 2>nul
copy /Y "%SAN_SCRIPT%" "%SAN_DIR%\build-script.bat" >nul
if "%SAN_VERSION%"=="__MALICIOUS__" goto :run_sanitizer_malicious
powershell -NoProfile -Command "$q=[string][char]34; $v='%SAN_VERSION%'.Replace('__Q__', $q); $f='%SAN_FUNDAMENTAL%'.Replace('__Q__', $q); [IO.File]::WriteAllText('%SAN_DIR%\fun.ini', ('version = ' + $v + [char]10)); [IO.File]::WriteAllText('%SAN_DIR%\vendor\fundamental\VERSION', ($f + [char]10)); [IO.File]::WriteAllText('%SAN_DIR%\expected-version.bin', ($f + [char]10))"
goto :run_sanitizer_after_write
:run_sanitizer_malicious
powershell -NoProfile -Command "$v='x'+[char]34+'&whoami>pwn.txt&'; [IO.File]::WriteAllText('%SAN_DIR%\fun.ini', ('version = '+$v+[char]10)); [IO.File]::WriteAllText('%SAN_DIR%\vendor\fundamental\VERSION', ($v+[char]10)); [IO.File]::WriteAllText('%SAN_DIR%\expected-version.bin', ($v+[char]10))"
:run_sanitizer_after_write
if errorlevel 1 (
    set FAIL_MSG=sanitizer %SAN_NAME% setup
    goto :fail
)
set "GCC_ARGS_LOG=%SAN_DIR%\gcc-args.log"
cd /d "%SAN_DIR%"
call build-script.bat >out.log 2>&1
if errorlevel 1 (
    type out.log
    set FAIL_MSG=sanitizer %SAN_NAME% failed
    goto :fail
)
if exist "%SAN_DIR%\pwn.txt" (
    set FAIL_MSG=sanitizer %SAN_NAME% ran injected command
    goto :fail
)
fc /b "%SAN_DIR%\vendor\fundamental\VERSION" "%SAN_DIR%\expected-version.bin" >nul
if errorlevel 1 (
    set FAIL_MSG=sanitizer %SAN_NAME% modified VERSION file bytes
    goto :fail
)
powershell -NoProfile -Command "$t=[IO.File]::ReadAllText('%SAN_DIR%\gcc-args.log'); if ($t.Contains('ghs_SuperSecretToken123')) { exit 2 }; $ev=[regex]::Escape('%SAN_EXP_V%'); $ef=[regex]::Escape('%SAN_EXP_F%'); if ($t -notmatch ('-DFUN_VERSION_STRING=[^ ]*' + $ev)) { exit 1 }; if ($t -notmatch ('-DFUN_FUNDAMENTAL_VERSION_STRING=[^ ]*' + $ef)) { exit 1 }" >nul 2>nul
set "SAN_CHECK=%ERRORLEVEL%"
if "%SAN_CHECK%"=="2" (
    type "%SAN_DIR%\gcc-args.log"
    set FAIL_MSG=sanitizer %SAN_NAME% leaked environment value into gcc args
    goto :fail
)
if not "%SAN_CHECK%"=="0" (
    type "%SAN_DIR%\gcc-args.log"
    set FAIL_MSG=sanitizer %SAN_NAME% defines
    goto :fail
)
exit /b 0

:run_expect
set EXPECT=%~1
shift
"%FUN_EXE%" %1 %2 %3 %4 >out.txt 2>err.txt
set RC=%ERRORLEVEL%
if not "%RC%"=="%EXPECT%" (
    echo [FAIL] exit %RC% expected %EXPECT% for %1 %2 %3 %4
    type out.txt
    type err.txt
    set FAIL_MSG=unexpected exit status
    goto :fail
)
exit /b 0

:assert_empty
for %%A in ("%~1") do if %%~zA GTR 0 (
    type "%~1"
    set FAIL_MSG=%~2
    goto :fail
)
exit /b 0

:assert_out
powershell -NoProfile -Command "$c=[IO.File]::ReadAllText('%~1'); if ($c -cne ($env:EXPECTED + [char]10)) { exit 1 }" >nul 2>nul
if errorlevel 1 (
    type "%~1"
    set FAIL_MSG=%~2
    goto :fail
)
exit /b 0

:assert_contains
findstr /C:"%~2" "%~1" >nul
if errorlevel 1 (
    type "%~1"
    set FAIL_MSG=%~3
    goto :fail
)
exit /b 0

:assert_no_pattern
findstr /C:"%~2" "%~1" >nul 2>nul
if not errorlevel 1 (
    type "%~1"
    set FAIL_MSG=%~3
    goto :fail
)
exit /b 0

:assert_equal
fc /b "%~1" "%~2" >nul
if errorlevel 1 (
    set FAIL_MSG=%~3
    goto :fail
)
exit /b 0

:assert_exists
if not exist "%~1" (
    set FAIL_MSG=%~2 - missing %~1
    goto :fail
)
exit /b 0

:assert_absent
if exist "%~1" (
    set FAIL_MSG=%~2 - unexpected %~1
    goto :fail
)
exit /b 0

:assert_no_staging
powershell -NoProfile -Command "if (Test-Path -LiteralPath 'vendor') { $bad=@(Get-ChildItem -LiteralPath 'vendor' -Recurse -Force | Where-Object { $_.Name -like '.fun-*' -and $_.Name -ne '.fun-installed' }); if ($bad.Count -gt 0) { exit 1 } }" >nul 2>nul
if errorlevel 1 (
    set FAIL_MSG=%~1
    goto :fail
)
exit /b 0

:snapshot_save
set TAG=%~1
if exist "snapshot-%TAG%.ini" del /q "snapshot-%TAG%.ini"
if exist "snapshot-%TAG%.ini.absent" del /q "snapshot-%TAG%.ini.absent"
if exist "snapshot-%TAG%-vendor" rmdir /s /q "snapshot-%TAG%-vendor"
if exist "snapshot-%TAG%.vendor.absent" del /q "snapshot-%TAG%.vendor.absent"
if exist fun.ini (
    copy /Y fun.ini "snapshot-%TAG%.ini" >nul
) else (
    echo absent>"snapshot-%TAG%.ini.absent"
)
if exist vendor (
    xcopy /E /I /Y /Q /H vendor "snapshot-%TAG%-vendor" >nul
    if errorlevel 1 exit /b 1
) else (
    echo absent>"snapshot-%TAG%.vendor.absent"
)
exit /b 0

:snapshot_compare
set TAG=%~1
if exist "snapshot-%TAG%.ini.absent" (
    if exist fun.ini exit /b 1
) else (
    if not exist fun.ini exit /b 1
    fc /b fun.ini "snapshot-%TAG%.ini" >nul 2>nul
    if errorlevel 1 exit /b 1
)
if exist "snapshot-%TAG%.vendor.absent" (
    if exist vendor exit /b 1
    exit /b 0
)
if not exist vendor exit /b 1
powershell -NoProfile -Command "$b='snapshot-%TAG%-vendor'; $a='vendor'; $bp=(Resolve-Path -LiteralPath $b).Path; $ap=(Resolve-Path -LiteralPath $a).Path; $bf=@(Get-ChildItem -LiteralPath $b -Recurse -Force -File | ForEach-Object { $_.FullName.Substring($bp.Length+1) } | Sort-Object); $af=@(Get-ChildItem -LiteralPath $a -Recurse -Force -File | ForEach-Object { $_.FullName.Substring($ap.Length+1) } | Sort-Object); if ($bf.Count -ne $af.Count) { exit 1 }; for ($i=0; $i -lt $bf.Count; $i++) { if ($bf[$i] -cne $af[$i]) { exit 1 } }; foreach ($rel in $bf) { $x=[IO.File]::ReadAllBytes((Join-Path $bp $rel)); $y=[IO.File]::ReadAllBytes((Join-Path $ap $rel)); if ($x.Length -ne $y.Length) { exit 1 }; for ($j=0; $j -lt $x.Length; $j++) { if ($x[$j] -ne $y[$j]) { exit 1 } } }" >nul 2>nul
if errorlevel 1 exit /b 1
exit /b 0

:fail
echo [FAIL] %FAIL_MSG%
cd /d "%ORIG_DIR%"
if exist "%WORK%" rmdir /s /q "%WORK%"
exit 1
