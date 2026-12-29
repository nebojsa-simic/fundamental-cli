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

cd /d "%ORIG_DIR%"
if exist "%WORK%" rmdir /s /q "%WORK%"
echo ========================================
echo CLI checks complete: %PASS% passed, %FAIL% failed
echo ========================================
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

:fail
echo [FAIL] %FAIL_MSG%
cd /d "%ORIG_DIR%"
if exist "%WORK%" rmdir /s /q "%WORK%"
exit 1
