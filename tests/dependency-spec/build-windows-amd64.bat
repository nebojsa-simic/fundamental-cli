@ECHO OFF
REM Build dependency specification unit tests — Windows AMD64
REM Run from: tests/dependency-spec/

set VENDOR=..\..\vendor\fundamental
set SRC=..\..\src

echo Building dependency-spec tests...

gcc ^
    --std=c17 -Os ^
    -nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables ^
    -mno-stack-arg-probe -e mainCRTStartup -mconsole ^
    -I %SRC% ^
    -I %VENDOR%\include ^
    %VENDOR%\arch\startup\windows-amd64\windows.c ^
    test.c ^
    %SRC%\package\spec.c ^
    %VENDOR%\src\string\stringOperations.c ^
    %VENDOR%\src\console\console.c ^
    %VENDOR%\arch\console\windows-amd64\console.c ^
    -lkernel32 ^
    -o test.exe

IF %ERRORLEVEL% NEQ 0 (
    echo Build FAILED
    exit /b 1
)

strip --strip-unneeded test.exe
echo Build complete: test.exe
