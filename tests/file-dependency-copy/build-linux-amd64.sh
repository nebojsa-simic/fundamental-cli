#!/bin/bash
set -e

# Build file-dependency-copy tests - Linux AMD64
# Run from: tests/file-dependency-copy/
# Linux tests must run on a renameat2-capable filesystem (ext4/tmpfs), not
# WSL 9p /mnt/c.

VENDOR="../../vendor/fundamental"
SRC="../../src"

echo "Building file-dependency-copy tests..."

gcc --std=c17 -Os \
    -I "$SRC" \
    -I "$VENDOR/include" \
    test.c \
    platform-linux-amd64.c \
    "$SRC/package/spec.c" \
    "$SRC/package/copy.c" \
    "../../arch/package/linux-amd64/copy.c" \
    "$VENDOR/src/string/stringOperations.c" \
    "$VENDOR/src/console/console.c" \
    "$VENDOR/arch/console/linux-amd64/console.c" \
    "$VENDOR/arch/memory/linux-amd64/memory.c" \
    -o test

strip --strip-unneeded test
echo "Build complete: test"
