#!/bin/bash
set -e

# Build tokenizer unit tests — Linux AMD64
# Run from: tests/tokenizer/

VENDOR="../../vendor/fundamental"
SRC="../../src"

gcc \
    --std=c17 -Os \
    -I "$SRC" \
    -I "$VENDOR/include" \
    test_tokenizer.c \
    platform-linux-amd64.c \
    "$SRC/tokenizer/tokenizer.c" \
    "$VENDOR/src/array/array.c" \
    "$VENDOR/src/async/async.c" \
    "$VENDOR/arch/async/linux-amd64/async.c" \
    "$VENDOR/arch/file/linux-amd64/fileRead.c" \
    "$VENDOR/arch/file/linux-amd64/fileReadMmap.c" \
    "$VENDOR/arch/file/linux-amd64/fileReadRing.c" \
    "$VENDOR/arch/file/linux-amd64/fileWrite.c" \
    "$VENDOR/arch/file/linux-amd64/fileWriteMmap.c" \
    "$VENDOR/arch/file/linux-amd64/fileWriteRing.c" \
    "$VENDOR/arch/file/linux-amd64/fileHandle.c" \
    "$VENDOR/arch/memory/linux-amd64/memory.c" \
    "$VENDOR/src/string/stringOperations.c" \
    "$VENDOR/src/string/stringConversion.c" \
    "$VENDOR/src/string/stringTemplate.c" \
    "$VENDOR/src/console/console.c" \
    "$VENDOR/arch/console/linux-amd64/console.c" \
    "$VENDOR/src/filesystem/path.c" \
    "$VENDOR/src/filesystem/file_exists.c" \
    "$VENDOR/src/filesystem/file_size.c" \
    "$VENDOR/arch/filesystem/linux-amd64/path.c" \
    "$VENDOR/arch/filesystem/linux-amd64/file_exists.c" \
    "$VENDOR/arch/filesystem/linux-amd64/file_size.c" \
    "$VENDOR/arch/filesystem/linux-amd64/directory.c" \
    "$VENDOR/src/platform/platform.c" \
    "$VENDOR/arch/platform/linux-amd64/platform.c" \
    -o test

strip --strip-unneeded test
echo "Build complete: test"
