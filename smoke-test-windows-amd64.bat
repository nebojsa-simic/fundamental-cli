@ECHO OFF
setlocal enabledelayedexpansion

echo ========================================
echo fundamental-cli smoke test (Windows)
echo ========================================
echo.

set "ORIG_DIR=%~dp0"
set "SMOKE_DIR=%ORIG_DIR%..\fundamental-cli-smoke"
cd /d "%ORIG_DIR%"
set PASS=0
set FAIL=0

if not exist "%ORIG_DIR%vendor\fundamental" goto :bootstrap
if not exist "%ORIG_DIR%fun.exe" goto :bootstrap
goto :after_bootstrap

:bootstrap
echo [BOOTSTRAP] Bootstrapping fun.exe and vendor dependencies
powershell -NoProfile -ExecutionPolicy Bypass -File "%ORIG_DIR%bootstrap-fun.ps1"
if errorlevel 1 (
    echo [FAIL] bootstrap failed
    exit /b 1
)
:after_bootstrap

REM -----------------------------------------------------------------------
echo [SETUP] Clean and create smoke directory
if exist "%SMOKE_DIR%" rmdir /s /q "%SMOKE_DIR%"
mkdir "%SMOKE_DIR%"
echo [PASS] smoke dir created
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [BUILD] Build fundamental-cli with root fun.exe build
copy /Y "%ORIG_DIR%build-windows-amd64.bat" "%SMOKE_DIR%\tracked-build-windows-amd64.bat" >nul
if errorlevel 1 (
    echo [FAIL] backup tracked build-windows-amd64.bat failed
    exit /b 1
)
"%ORIG_DIR%fun.exe" build
set "ROOT_BUILD_RC=%ERRORLEVEL%"
copy /Y "%SMOKE_DIR%\tracked-build-windows-amd64.bat" "%ORIG_DIR%build-windows-amd64.bat" >nul
if errorlevel 1 (
    echo [FAIL] restore tracked build-windows-amd64.bat failed
    exit /b 1
)
if not "%ROOT_BUILD_RC%"=="0" (
    echo [FAIL] fun.exe build failed with exit code %ROOT_BUILD_RC%
    exit /b 1
)
echo [PASS] fun.exe built fun.exe successfully
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [SETUP] Copy fun.exe to smoke dir
copy /Y "%ORIG_DIR%build\fun-windows-amd64.exe" "%SMOKE_DIR%\fun.exe" >nul
if errorlevel 1 (
    echo [FAIL] copy build\fun-windows-amd64.exe failed
    exit /b 1
)
echo [PASS] fun.exe copied
set /a PASS+=1

REM -----------------------------------------------------------------------
cd /d "%SMOKE_DIR%"

echo.
echo [INIT] Run: fun init
"%SMOKE_DIR%\fun.exe" init
if errorlevel 1 (
    echo [FAIL] fun init returned non-zero
    exit /b 1
)
echo [PASS] fun init exited 0
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [CHECK] Files created by fun init

for %%f in (
    src\main.c
    src\cli.c
    src\cli.h
    src\commands\cmd_version.c
    src\commands\cmd_version.h
    src\commands\cmd_help.c
    src\commands\cmd_help.h
    build-windows-amd64.bat
    build-linux-amd64.sh
    fun.ini
    README.md
) do (
    if exist "%%f" (
        echo [PASS] %%f exists
        set /a PASS+=1
    ) else (
        echo [FAIL] %%f missing
        set /a FAIL+=1
    )
)

if %FAIL% neq 0 exit /b 1

REM -----------------------------------------------------------------------
echo.
echo [VENDOR] Verify installed fundamental tree
if defined FUN_SMOKE_LOCAL_FUNDAMENTAL goto :local_mode
goto :metadata_check

:local_mode
echo [LOCAL] Using sibling fundamental ref: %FUN_SMOKE_LOCAL_FUNDAMENTAL%
powershell -NoProfile -Command "$p=Join-Path (Get-Location) 'fun.ini'; $text=[IO.File]::ReadAllText($p); $pattern='(?m)^([ \t]*fundamental[ \t]*=[ \t]*)[^\r\n]*'; if($text -notmatch $pattern){ exit 1 }; $replacement='${1}git+file://../fundamental@' + $env:FUN_SMOKE_LOCAL_FUNDAMENTAL; $new=[regex]::Replace($text,$pattern,$replacement,1); [IO.File]::WriteAllText($p,$new)"
if errorlevel 1 (
    echo [FAIL] rewrite smoke manifest for local fundamental failed
    exit /b 1
)
"%SMOKE_DIR%\fun.exe" install
if errorlevel 1 (
    echo [FAIL] local fundamental fun install returned non-zero
    exit /b 1
)
echo [PASS] fun install installed local fundamental
set /a PASS+=1

:metadata_check
powershell -NoProfile -Command "$dep=(Get-Content -LiteralPath 'fun.ini' | Where-Object { $_ -match '^\s*fundamental\s*=' } | Select-Object -First 1); if(-not $dep){ Write-Host 'missing fundamental dependency line'; exit 1 }; $spec=($dep -replace '^\s*fundamental\s*=\s*','').Trim(); $mp=Join-Path 'vendor\fundamental' '.fun-installed'; $vp=Join-Path 'vendor\fundamental' 'VERSION'; if(-not (Test-Path -LiteralPath $mp) -or -not (Test-Path -LiteralPath $vp)){ Write-Host 'missing marker or VERSION'; exit 1 }; $marker=[IO.File]::ReadAllText($mp); if($marker -cne $spec){ Write-Host ('marker mismatch: ' + $marker); exit 1 }; if($env:FUN_SMOKE_LOCAL_FUNDAMENTAL){ $commit=(& git -C (Join-Path '..' 'fundamental') rev-parse ($env:FUN_SMOKE_LOCAL_FUNDAMENTAL + '^{commit}')); if($LASTEXITCODE -ne 0 -or -not $commit){ Write-Host 'cannot resolve local fundamental ref'; exit 1 }; $expected=($commit -join '').Trim().ToLowerInvariant() } else { $m=[regex]::Match($spec,'@([^#]+)'); if(-not $m.Success){ Write-Host 'cannot extract tag'; exit 1 }; $expected=$m.Groups[1].Value }; $ver=[IO.File]::ReadAllText($vp); if($ver -cne ($expected + [char]10)){ Write-Host ('VERSION mismatch: ' + $ver); exit 1 }"
if errorlevel 1 (
    echo [FAIL] vendor marker or VERSION verification failed
    exit /b 1
)
if not exist "vendor\fundamental\include\fundamental\string\string.h" (
    echo [FAIL] vendor\fundamental\include\fundamental\string\string.h missing
    exit /b 1
)
echo [PASS] .fun-installed and VERSION match manifest
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [BUILD] Run scaffolded build-windows-amd64.bat directly
copy /Y build-windows-amd64.bat scaffold-template.bat >nul
if errorlevel 1 (
    echo [FAIL] save scaffold template failed
    exit /b 1
)
call build-windows-amd64.bat >scaffold-build.log 2>&1
if errorlevel 1 (
    type scaffold-build.log
    echo [FAIL] scaffold build-windows-amd64.bat failed
    exit /b 1
)
echo [PASS] scaffold build-windows-amd64.bat exited 0
set /a PASS+=1

if not exist "%SMOKE_DIR%\build\my-project-windows-amd64.exe" (
    echo [FAIL] build\my-project-windows-amd64.exe not found
    exit /b 1
)
echo [PASS] build\my-project-windows-amd64.exe exists
set /a PASS+=1

if defined FUN_SMOKE_LOCAL_FUNDAMENTAL goto :after_sanitize
echo.
echo [SANITIZE] Scaffold script sanitizes version values
copy /Y fun.ini fun.ini.sanitize.bak >nul
copy /Y vendor\fundamental\VERSION version.sanitize.bak >nul
if not exist "%SMOKE_DIR%\sanitize-logbin" mkdir "%SMOKE_DIR%\sanitize-logbin"
powershell -NoProfile -Command "$q=[char]34; $lines=@('#include <stdio.h>','#include <stdlib.h>','int main(int argc, char **argv) {',('    const char *p = getenv(' + $q + 'GCC_ARGS_LOG' + $q + ');'),'    if (p) {',('        FILE *f = fopen(p, ' + $q + 'a' + $q + ');'),'        if (f) {','            for (int i = 1; i < argc; i++) {','                fputs(argv[i], f);','                fputc(10, f);','            }','            fclose(f);','        }','    }','    return 0;','}'); [IO.File]::WriteAllText('sanitize-logbin\fake_gcc.c', ($lines -join [char]10))"
if errorlevel 1 (
    call :sanitize_restore
    echo [FAIL] sanitize fake gcc source setup failed
    exit /b 1
)
gcc -o "sanitize-logbin\gcc.exe" "sanitize-logbin\fake_gcc.c"
if errorlevel 1 (
    call :sanitize_restore
    echo [FAIL] sanitize fake gcc compile failed
    exit /b 1
)
copy /Y "sanitize-logbin\gcc.exe" "sanitize-logbin\strip.exe" >nul
if errorlevel 1 (
    call :sanitize_restore
    echo [FAIL] sanitize fake strip setup failed
    exit /b 1
)
set "SAN_OLD_PATH=%PATH%"
set "PATH=%SMOKE_DIR%\sanitize-logbin;%PATH%"
set "SECRET=ghs_SuperSecretToken123"
call :run_scaffold_sanitizer malicious "__MALICIOUS__" "__MALICIOUS__" "unknown" "unknown"
if errorlevel 1 exit /b 1
call :run_scaffold_sanitizer env-placeholder "__ENV__" "__ENV__" "unknown" "unknown"
if errorlevel 1 exit /b 1
call :run_scaffold_sanitizer space "a b" "a b" "unknown" "unknown"
if errorlevel 1 exit /b 1
call :run_scaffold_sanitizer bang "__BANG__" "__BANG__" "unknown" "unknown"
if errorlevel 1 exit /b 1
call :run_scaffold_sanitizer safe-rc "1.2.3-rc.1+build" "v0.3.1" "1.2.3-rc.1+build" "v0.3.1"
if errorlevel 1 exit /b 1
call :run_scaffold_sanitizer safe-commit "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1" "v0.3.1" "CF640C350E5692DDD0B244B204B7D1D5FF850ED1"
if errorlevel 1 exit /b 1
set "SECRET="
set "PATH=%SAN_OLD_PATH%"
call :sanitize_restore
echo [PASS] scaffold script sanitizes version values without execution
set /a PASS+=1
:after_sanitize

if defined FUN_SMOKE_LOCAL_FUNDAMENTAL goto :after_negative
echo.
echo [NEGATIVE] Scaffold script fails fast on compile error
copy /Y src\cli.c src-cli-backup.c >nul
if errorlevel 1 (
    echo [FAIL] backup scaffold source failed
    exit /b 1
)
echo #error injected scaffold compile failure>>src\cli.c
call build-windows-amd64.bat >negative-build.log 2>&1
set "NEG_RC=%ERRORLEVEL%"
copy /Y src-cli-backup.c src\cli.c >nul
if not "%NEG_RC%"=="0" goto :negative_failed_ok
echo [FAIL] scaffold script succeeded despite compile error
exit /b 1
:negative_failed_ok
findstr /C:"Build complete" negative-build.log >nul 2>nul
if not errorlevel 1 (
    echo [FAIL] scaffold script printed Build complete after compile error
    exit /b 1
)
echo [PASS] scaffold script stops on first failure
set /a PASS+=1
:after_negative

REM -----------------------------------------------------------------------
echo.
echo [BUILD] Run: fun build
"%SMOKE_DIR%\fun.exe" build
if errorlevel 1 (
    echo [FAIL] fun build returned non-zero
    exit /b 1
)
echo [PASS] fun build exited 0
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [CHECK] Build output

if not exist "%SMOKE_DIR%\build\my-project-windows-amd64.exe" (
    echo [FAIL] build\my-project-windows-amd64.exe not found
    exit /b 1
)
echo [PASS] build\my-project-windows-amd64.exe exists
set /a PASS+=1

if defined FUN_SMOKE_LOCAL_FUNDAMENTAL goto :after_template_sync
echo.
echo [CHECK] Scaffold template matches fun build-generated script
powershell -NoProfile -Command "function Norm($p){ $tokens=@(); foreach($line in Get-Content -LiteralPath $p){ $t=$line.Trim(); if($t -eq ''){ continue }; if($t.StartsWith('#') -or $t.StartsWith('REM ') -or $t -eq 'REM' -or $t.StartsWith('@ECHO')){ continue }; foreach($tok in ($t -split '\s+')){ if($tok -ne ''){ $tokens += $tok } } }; $arr=[string[]]$tokens; [Array]::Sort($arr,[System.StringComparer]::Ordinal); return ($arr -join [char]10) }; $a=Norm 'scaffold-template.bat'; $b=Norm 'build-windows-amd64.bat'; if($a -cne $b){ Write-Host 'scaffold script template drift from generated script'; exit 1 }"
if errorlevel 1 (
    echo [FAIL] scaffold script template drift from generated script
    exit /b 1
)
echo [PASS] scaffold template synchronized with generator output
set /a PASS+=1
:after_template_sync

REM -----------------------------------------------------------------------
echo.
echo [RUN] Execute build\my-project-windows-amd64.exe
"%SMOKE_DIR%\build\my-project-windows-amd64.exe"
if errorlevel 1 (
    echo [FAIL] build\my-project-windows-amd64.exe exited non-zero
    exit /b 1
)
echo [PASS] build\my-project-windows-amd64.exe ran successfully
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo [BOOTSTRAP] Run bootstrap fixture tests
powershell -NoProfile -ExecutionPolicy Bypass -File "%ORIG_DIR%.github\scripts\test-bootstrap-fun.ps1"
if errorlevel 1 (
    echo [FAIL] bootstrap fixture tests failed
    exit /b 1
)
echo [PASS] bootstrap fixture tests passed
set /a PASS+=1

REM -----------------------------------------------------------------------
echo.
echo ========================================
echo Smoke test complete: %PASS% passed, %FAIL% failed
echo ========================================
exit /b 0

:run_scaffold_sanitizer
set "SAN_NAME=%~1"
set "SAN_VERSION=%~2"
set "SAN_FUND=%~3"
set "SAN_EXP_V=%~4"
set "SAN_EXP_F=%~5"
if "%SAN_VERSION%"=="__MALICIOUS__" goto :rss_values_malicious
if "%SAN_VERSION%"=="__ENV__" goto :rss_values_env
if "%SAN_VERSION%"=="__BANG__" goto :rss_values_bang
powershell -NoProfile -Command "[IO.File]::WriteAllText('fun.ini', ('version = ' + '%SAN_VERSION%' + [char]10)); [IO.File]::WriteAllText('vendor\fundamental\VERSION', ('%SAN_FUND%' + [char]10))"
goto :rss_after_write
:rss_values_malicious
powershell -NoProfile -Command "$v='x'+[char]34+'&whoami>pwn.txt&'; [IO.File]::WriteAllText('fun.ini', ('version = '+$v+[char]10)); [IO.File]::WriteAllText('vendor\fundamental\VERSION', ($v+[char]10))"
goto :rss_after_write
:rss_values_env
powershell -NoProfile -Command "$v=[string][char]33+'SECRET'+[char]33; [IO.File]::WriteAllText('fun.ini', ('version = '+$v+[char]10)); [IO.File]::WriteAllText('vendor\fundamental\VERSION', ($v+[char]10))"
goto :rss_after_write
:rss_values_bang
powershell -NoProfile -Command "$v='a'+[char]33+'b'; [IO.File]::WriteAllText('fun.ini', ('version = '+$v+[char]10)); [IO.File]::WriteAllText('vendor\fundamental\VERSION', ($v+[char]10))"
:rss_after_write
if errorlevel 1 (
    call :sanitize_restore
    echo [FAIL] sanitize fixture setup failed for %SAN_NAME%
    exit /b 1
)
copy /Y vendor\fundamental\VERSION "expected-%SAN_NAME%-version.bin" >nul
set "GCC_ARGS_LOG=%SMOKE_DIR%\gcc-args-%SAN_NAME%.log"
if exist "%GCC_ARGS_LOG%" del /q "%GCC_ARGS_LOG%"
call build-windows-amd64.bat >"sanitize-%SAN_NAME%.log" 2>&1
if errorlevel 1 (
    type "sanitize-%SAN_NAME%.log"
    call :sanitize_restore
    echo [FAIL] scaffold script failed for sanitizer case %SAN_NAME%
    exit /b 1
)
if exist pwn.txt (
    call :sanitize_restore
    echo [FAIL] scaffold script executed injected version command for %SAN_NAME%
    exit /b 1
)
fc /b vendor\fundamental\VERSION "expected-%SAN_NAME%-version.bin" >nul
if errorlevel 1 (
    call :sanitize_restore
    echo [FAIL] scaffold script modified VERSION file bytes for %SAN_NAME%
    exit /b 1
)
powershell -NoProfile -Command "$t=[IO.File]::ReadAllText('%GCC_ARGS_LOG%'); if ($t.Contains('ghs_SuperSecretToken123')) { exit 2 }; $ev=[regex]::Escape('%SAN_EXP_V%'); $ef=[regex]::Escape('%SAN_EXP_F%'); if ($t -notmatch ('-DFUN_VERSION_STRING=[^ ]*' + $ev)) { exit 1 }; if ($t -notmatch ('-DFUN_FUNDAMENTAL_VERSION_STRING=[^ ]*' + $ef)) { exit 1 }" >nul 2>nul
set "SAN_CHECK=%ERRORLEVEL%"
if "%SAN_CHECK%"=="2" (
    type "%GCC_ARGS_LOG%"
    call :sanitize_restore
    echo [FAIL] scaffold script leaked environment value for %SAN_NAME%
    exit /b 1
)
if not "%SAN_CHECK%"=="0" (
    type "%GCC_ARGS_LOG%"
    call :sanitize_restore
    echo [FAIL] scaffold script define mismatch for %SAN_NAME%
    exit /b 1
)
exit /b 0

:sanitize_restore
copy /Y fun.ini.sanitize.bak fun.ini >nul
copy /Y version.sanitize.bak vendor\fundamental\VERSION >nul
exit /b 0
