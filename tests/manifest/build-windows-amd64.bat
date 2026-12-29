@ECHO OFF
REM Build dependency manifest tests - Windows AMD64
REM Run from: tests/manifest/

echo Building dependency-manifest tests...

gcc ^
    --std=c17 -Os ^
    -nostdlib -fno-builtin -fno-exceptions -fno-unwind-tables ^
    -DFUN_INI_TEST_SEAMS ^
    -e mainCRTStartup -mconsole ^
    -I . ^
    -I ..\..\src ^
    -I ..\..\include ^
    -I ..\..\vendor\fundamental\include ^
    -I ..\..\vendor\fundamental\src ^
    test.c ^
    platform-windows-amd64.c ^
    ..\..\src\package\manifest.c ^
    ..\..\src\package\spec.c ^
    ..\..\src\package\copy.c ^
    ..\..\arch\package\windows-amd64\copy.c ^
    ..\..\vendor\fundamental\arch\startup\windows-amd64\windows.c ^
    ..\..\vendor\fundamental\src\async\async.c ^
    ..\..\vendor\fundamental\src\config\cliParser.c ^
    ..\..\vendor\fundamental\src\config\config.c ^
    ..\..\vendor\fundamental\src\config\iniParser.c ^
    ..\..\vendor\fundamental\src\config\iniWriter.c ^
    ..\..\vendor\fundamental\src\console\console.c ^
    ..\..\vendor\fundamental\src\filesystem\directory.c ^
    ..\..\vendor\fundamental\src\filesystem\file_create.c ^
    ..\..\vendor\fundamental\src\filesystem\file_exists.c ^
    ..\..\vendor\fundamental\src\filesystem\file_size.c ^
    ..\..\vendor\fundamental\src\filesystem\path.c ^
    ..\..\vendor\fundamental\src\hashmap\hashmap.c ^
    ..\..\vendor\fundamental\src\platform\platform.c ^
    ..\..\vendor\fundamental\src\string\stringConversion.c ^
    ..\..\vendor\fundamental\src\string\stringOperations.c ^
    ..\..\vendor\fundamental\src\string\stringValidation.c ^
    ..\..\vendor\fundamental\src\stream\streamFromFile.c ^
    ..\..\vendor\fundamental\src\stream\streamRead.c ^
    ..\..\vendor\fundamental\arch\async\windows-amd64\async.c ^
    ..\..\vendor\fundamental\arch\config\windows-amd64\env.c ^
    ..\..\vendor\fundamental\arch\config\windows-amd64\iniReplace.c ^
    ..\..\vendor\fundamental\arch\console\windows-amd64\console.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileHandle.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileRead.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileReadMmap.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileReadRing.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileWrite.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileWriteMmap.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileWriteRing.c ^
    ..\..\vendor\fundamental\arch\filesystem\windows-amd64\directory.c ^
    ..\..\vendor\fundamental\arch\filesystem\windows-amd64\file_create.c ^
    ..\..\vendor\fundamental\arch\filesystem\windows-amd64\file_exists.c ^
    ..\..\vendor\fundamental\arch\filesystem\windows-amd64\file_size.c ^
    ..\..\vendor\fundamental\arch\filesystem\windows-amd64\path.c ^
    ..\..\vendor\fundamental\arch\memory\windows-amd64\memory.c ^
    ..\..\vendor\fundamental\arch\platform\windows-amd64\platform.c ^
    ..\..\vendor\fundamental\arch\sync\windows-amd64\sync.c ^
    -lkernel32 -lws2_32 -ladvapi32 ^
    -o test.exe

IF %ERRORLEVEL% NEQ 0 (
    echo Build FAILED
    exit /b 1
)

strip --strip-unneeded test.exe
echo Build complete: test.exe
