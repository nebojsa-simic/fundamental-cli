#!/bin/bash
set -e

# Build dependency manifest tests - Linux AMD64
# Run from: tests/manifest/

echo "Building dependency-manifest tests..."

gcc --std=c17 -Os \
    -DFUN_INI_TEST_SEAMS \
    -I . \
    -I ../../src \
    -I ../../include \
    -I ../../vendor/fundamental/include \
    -I ../../vendor/fundamental/src \
    test.c \
    platform-linux-amd64.c \
    ../../src/package/manifest.c \
    ../../src/package/spec.c \
    ../../src/package/copy.c \
    ../../arch/package/linux-amd64/copy.c \
    ../../vendor/fundamental/src/async/async.c \
    ../../vendor/fundamental/src/config/cliParser.c \
    ../../vendor/fundamental/src/config/config.c \
    ../../vendor/fundamental/src/config/iniParser.c \
    ../../vendor/fundamental/src/config/iniWriter.c \
    ../../vendor/fundamental/src/console/console.c \
    ../../vendor/fundamental/src/filesystem/directory.c \
    ../../vendor/fundamental/src/filesystem/file_create.c \
    ../../vendor/fundamental/src/filesystem/file_exists.c \
    ../../vendor/fundamental/src/filesystem/file_size.c \
    ../../vendor/fundamental/src/filesystem/path.c \
    ../../vendor/fundamental/src/hashmap/hashmap.c \
    ../../vendor/fundamental/src/platform/platform.c \
    ../../vendor/fundamental/src/string/stringConversion.c \
    ../../vendor/fundamental/src/string/stringOperations.c \
    ../../vendor/fundamental/src/string/stringValidation.c \
    ../../vendor/fundamental/src/stream/streamFromFile.c \
    ../../vendor/fundamental/src/stream/streamRead.c \
    ../../vendor/fundamental/arch/async/linux-amd64/async.c \
    ../../vendor/fundamental/arch/config/linux-amd64/env.c \
    ../../vendor/fundamental/arch/config/linux-amd64/iniReplace.c \
    ../../vendor/fundamental/arch/console/linux-amd64/console.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileHandle.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileRead.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileReadMmap.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileReadRing.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileWrite.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileWriteMmap.c \
    ../../vendor/fundamental/arch/file/linux-amd64/fileWriteRing.c \
    ../../vendor/fundamental/arch/filesystem/linux-amd64/directory.c \
    ../../vendor/fundamental/arch/filesystem/linux-amd64/file_create.c \
    ../../vendor/fundamental/arch/filesystem/linux-amd64/file_exists.c \
    ../../vendor/fundamental/arch/filesystem/linux-amd64/file_size.c \
    ../../vendor/fundamental/arch/filesystem/linux-amd64/path.c \
    ../../vendor/fundamental/arch/memory/linux-amd64/memory.c \
    ../../vendor/fundamental/arch/platform/linux-amd64/platform.c \
    ../../vendor/fundamental/arch/sync/linux-amd64/sync.c \
    -o test

strip --strip-unneeded test
echo "Build complete: test"
