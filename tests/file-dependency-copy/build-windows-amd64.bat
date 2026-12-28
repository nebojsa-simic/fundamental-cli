@ECHO OFF
REM Build file-dependency-copy integration tests - Windows AMD64
REM Run from: tests\file-dependency-copy\

set VENDOR=..\..\vendor\fundamental
set SRC=..\..\src

echo Building file-dependency-copy tests...

gcc ^
    --std=c17 -Os ^
    -nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables ^
    -e mainCRTStartup -mconsole ^
    -I %SRC% ^
    -I %VENDOR%\include ^
    %VENDOR%\arch\startup\windows-amd64\windows.c ^
    test.c ^
    platform-windows-amd64.c ^
    %SRC%\package\spec.c ^
    %SRC%\package\copy.c ^
    ..\..\arch\package\windows-amd64\copy.c ^
    %VENDOR%\arch\memory\windows-amd64\memory.c ^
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
