@ECHO OFF
REM Build dependency-commands integration tests - Windows AMD64
REM Run from: tests\dependency-commands\

echo Building dependency-commands tests...

if not exist build mkdir build

gcc -c --std=c17 -Os -fno-math-errno -I . -I ..\..\include -I ..\..\src -I ..\..\vendor\fundamental\include -mavx2 -mfma ..\..\vendor\fundamental\arch\math\avx2\vector.c -o build/math_avx2_vector.o
IF %ERRORLEVEL% NEQ 0 exit /b 1
gcc -c --std=c17 -Os -fno-math-errno -I . -I ..\..\include -I ..\..\src -I ..\..\vendor\fundamental\include -mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma ..\..\vendor\fundamental\arch\math\avx512\vector.c -o build/math_avx512_vector.o
IF %ERRORLEVEL% NEQ 0 exit /b 1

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
    ..\..\vendor\fundamental\arch\startup\windows-amd64\windows.c ^
    test.c ^
    platform-windows-amd64.c ^
    ..\..\src\build\config.c ^
    ..\..\src\build\executor.c ^
    ..\..\src\build\generator.c ^
    ..\..\src\commands\cmd_build.c ^
    ..\..\src\commands\cmd_clean.c ^
    ..\..\src\commands\cmd_init.c ^
    ..\..\src\package\copy.c ^
    ..\..\src\package\dependency.c ^
    ..\..\src\package\git.c ^
    ..\..\src\package\github.c ^
    ..\..\src\package\manifest.c ^
    ..\..\src\package\marker.c ^
    ..\..\src\package\spec.c ^
    ..\..\arch\package\windows-amd64\copy.c ^
    ..\..\arch\build\windows-amd64\executor.c ^
    ..\..\arch\build\windows-amd64\generator.c ^
    ..\..\arch\build\windows-amd64\platform.c ^
    ..\..\vendor\fundamental\src\archive\extract.c ^
    ..\..\vendor\fundamental\src\archive\tar.c ^
    ..\..\vendor\fundamental\src\array\array.c ^
    ..\..\vendor\fundamental\src\async\async.c ^
    ..\..\vendor\fundamental\src\bignumber\bignumber.c ^
    ..\..\vendor\fundamental\src\compression\adler32.c ^
    ..\..\vendor\fundamental\src\compression\compression.c ^
    ..\..\vendor\fundamental\src\compression\crc32.c ^
    ..\..\vendor\fundamental\src\compression\gzip.c ^
    ..\..\vendor\fundamental\src\compression\inflate.c ^
    ..\..\vendor\fundamental\src\compression\zlib.c ^
    ..\..\vendor\fundamental\src\compute\compute_graph.c ^
    ..\..\vendor\fundamental\src\config\cliParser.c ^
    ..\..\vendor\fundamental\src\config\config.c ^
    ..\..\vendor\fundamental\src\config\iniParser.c ^
    ..\..\vendor\fundamental\src\config\iniWriter.c ^
    ..\..\vendor\fundamental\src\console\console.c ^
    ..\..\vendor\fundamental\src\crypto\aes.c ^
    ..\..\vendor\fundamental\src\crypto\aes_gcm.c ^
    ..\..\vendor\fundamental\src\crypto\ec_p256.c ^
    ..\..\vendor\fundamental\src\crypto\ec_p384.c ^
    ..\..\vendor\fundamental\src\crypto\hmac.c ^
    ..\..\vendor\fundamental\src\crypto\pem.c ^
    ..\..\vendor\fundamental\src\crypto\rsa.c ^
    ..\..\vendor\fundamental\src\crypto\sha256.c ^
    ..\..\vendor\fundamental\src\crypto\sha384.c ^
    ..\..\vendor\fundamental\src\crypto\tls_root_certs.c ^
    ..\..\vendor\fundamental\src\crypto\x509.c ^
    ..\..\vendor\fundamental\src\dns\dns.c ^
    ..\..\vendor\fundamental\src\filesystem\directory.c ^
    ..\..\vendor\fundamental\src\filesystem\file_create.c ^
    ..\..\vendor\fundamental\src\filesystem\file_exists.c ^
    ..\..\vendor\fundamental\src\filesystem\file_size.c ^
    ..\..\vendor\fundamental\src\filesystem\path.c ^
    ..\..\vendor\fundamental\src\filesystem\walk.c ^
    ..\..\vendor\fundamental\src\gguf\gguf.c ^
    ..\..\vendor\fundamental\src\gguf\gguf_dequant.c ^
    ..\..\vendor\fundamental\src\hashmap\hashmap.c ^
    ..\..\vendor\fundamental\src\http\http.c ^
    ..\..\vendor\fundamental\src\json\tokenizer.c ^
    ..\..\vendor\fundamental\src\logging\logging.c ^
    ..\..\vendor\fundamental\src\math\math_init.c ^
    ..\..\vendor\fundamental\src\math\math_kernels.c ^
    ..\..\vendor\fundamental\src\math\math_scalar.c ^
    ..\..\vendor\fundamental\src\network\network.c ^
    ..\..\vendor\fundamental\src\network\server\server.c ^
    ..\..\vendor\fundamental\src\object-pool\object-pool.c ^
    ..\..\vendor\fundamental\src\platform\platform.c ^
    ..\..\vendor\fundamental\src\process\process.c ^
    ..\..\vendor\fundamental\src\random\random.c ^
    ..\..\vendor\fundamental\src\rbtree\rbtree.c ^
    ..\..\vendor\fundamental\src\set\set.c ^
    ..\..\vendor\fundamental\src\shutdown\shutdown.c ^
    ..\..\vendor\fundamental\src\startup\startup.c ^
    ..\..\vendor\fundamental\src\stream\streamFromFile.c ^
    ..\..\vendor\fundamental\src\stream\streamFromMemory.c ^
    ..\..\vendor\fundamental\src\stream\streamRead.c ^
    ..\..\vendor\fundamental\src\string\stringConversion.c ^
    ..\..\vendor\fundamental\src\string\stringOperations.c ^
    ..\..\vendor\fundamental\src\string\stringTemplate.c ^
    ..\..\vendor\fundamental\src\string\stringValidation.c ^
    ..\..\vendor\fundamental\src\thread_pool\thread_pool.c ^
    ..\..\vendor\fundamental\src\tls\tls_default_roots.c ^
    ..\..\vendor\fundamental\src\tls\tls_handshake.c ^
    ..\..\vendor\fundamental\src\tls\tls_keys.c ^
    ..\..\vendor\fundamental\src\tls\tls_prf.c ^
    ..\..\vendor\fundamental\src\tls\tls_record.c ^
    ..\..\vendor\fundamental\src\tls\tls_roots.c ^
    ..\..\vendor\fundamental\src\trace\trace.c ^
    ..\..\vendor\fundamental\src\tsv\tsv.c ^
    ..\..\vendor\fundamental\arch\async\windows-amd64\async.c ^
    ..\..\vendor\fundamental\arch\config\windows-amd64\env.c ^
    ..\..\vendor\fundamental\arch\config\windows-amd64\iniReplace.c ^
    ..\..\vendor\fundamental\arch\console\windows-amd64\console.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileAppend.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileHandle.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileLock.c ^
    ..\..\vendor\fundamental\arch\file\windows-amd64\fileNotification.c ^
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
    ..\..\vendor\fundamental\arch\gguf\windows-amd64\mmap.c ^
    ..\..\vendor\fundamental\arch\logging\windows-amd64\logging.c ^
    ..\..\vendor\fundamental\arch\math\windows-amd64\cpu_features.c ^
    ..\..\vendor\fundamental\arch\memory\windows-amd64\memory.c ^
    ..\..\vendor\fundamental\arch\network\server\windows-amd64\server.c ^
    ..\..\vendor\fundamental\arch\network\windows-amd64\network.c ^
    ..\..\vendor\fundamental\arch\platform\windows-amd64\platform.c ^
    ..\..\vendor\fundamental\arch\process\windows-amd64\process.c ^
    ..\..\vendor\fundamental\arch\shutdown\windows-amd64\atomic.c ^
    ..\..\vendor\fundamental\arch\signals\windows-amd64\signal.c ^
    ..\..\vendor\fundamental\arch\sync\windows-amd64\sync.c ^
    ..\..\vendor\fundamental\arch\thread_pool\windows-amd64\thread_pool.c ^
    ..\..\vendor\fundamental\arch\timing\windows-amd64\timing.c ^
    ..\..\vendor\fundamental\arch\tls\windows-amd64\tls.c ^
    build/math_avx2_vector.o ^
    build/math_avx512_vector.o ^
    -lkernel32 -lws2_32 -ladvapi32 ^
    -o test.exe

IF %ERRORLEVEL% NEQ 0 (
    echo Build FAILED
    exit /b 1
)

strip --strip-unneeded test.exe
echo Build complete: test.exe
