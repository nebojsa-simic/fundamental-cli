#!/bin/bash
set -e

# Build dependency specification unit tests — Linux AMD64
# Run from: tests/dependency-spec/

VENDOR="../../vendor/fundamental"
SRC="../../src"

echo "Building dependency-spec tests..."

gcc --std=c17 -Os \
    -I "$SRC" \
    -I "$VENDOR/include" \
    test.c \
    "$SRC/package/spec.c" \
    "$VENDOR/src/string/stringOperations.c" \
    "$VENDOR/src/console/console.c" \
    "$VENDOR/arch/console/linux-amd64/console.c" \
    -o test

strip --strip-unneeded test
echo "Build complete: test"
