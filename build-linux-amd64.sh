#!/bin/bash
# Compile fundamental CLI - Complete standalone build
# Uses -nostdlib to exclude standard C library
# Uses -ffreestanding so no hosted C runtime is assumed
# Uses -fno-builtin to prevent compiler builtin substitution
# Uses the Linux startup _start entry point from vendor/fundamental/arch/startup/linux-amd64/linux.c
# Fails fast on any compile, link, or strip error

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -d "$SCRIPT_DIR/vendor/fundamental" ]; then
    bash "$SCRIPT_DIR/bootstrap-fun.sh" || exit 1
fi

mkdir -p build

# Read version from fun.ini (default: unknown)
FUN_VERSION="unknown"
if [ -f fun.ini ]; then
    FUN_VERSION="$(sed -n 's/^[[:space:]]*version[[:space:]]*=[[:space:]]*//p' fun.ini | head -n 1 | sed 's/[[:space:]]*$//; s/^"\(.*\)"$/\1/')"
    if [ -z "$FUN_VERSION" ]; then
        FUN_VERSION="unknown"
    fi
fi
case "$FUN_VERSION" in ''|*[!A-Za-z0-9._+/-]*) FUN_VERSION="unknown" ;; esac
if [ "${#FUN_VERSION}" -gt 255 ]; then
    FUN_VERSION="unknown"
fi

# Read fundamental version (first line, default: unknown)
FUN_FUNDAMENTAL_VERSION="unknown"
if [ -f vendor/fundamental/VERSION ]; then
    FUN_FUNDAMENTAL_RAW=""
    IFS= read -r FUN_FUNDAMENTAL_RAW < vendor/fundamental/VERSION || true
    FUN_FUNDAMENTAL_VERSION="$(printf '%s' "$FUN_FUNDAMENTAL_RAW" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//')"
    if [ -z "$FUN_FUNDAMENTAL_VERSION" ]; then
        FUN_FUNDAMENTAL_VERSION="unknown"
    fi
fi
case "$FUN_FUNDAMENTAL_VERSION" in ''|*[!A-Za-z0-9._+/-]*) FUN_FUNDAMENTAL_VERSION="unknown" ;; esac
if [ "${#FUN_FUNDAMENTAL_VERSION}" -gt 255 ]; then
    FUN_FUNDAMENTAL_VERSION="unknown"
fi

# Compile math ISA objects
gcc -c --std=c17 -Os -fno-math-errno -I . -I include -I src -I vendor/fundamental/include -mavx2 -mfma vendor/fundamental/arch/math/avx2/vector.c -o build/math_avx2_vector.o
gcc -c --std=c17 -Os -fno-math-errno -I . -I include -I src -I vendor/fundamental/include -mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma vendor/fundamental/arch/math/avx512/vector.c -o build/math_avx512_vector.o

# Compile and link with GCC
gcc \
    --std=c17 -Os \
    -nostdlib \
    -ffreestanding \
    -fno-builtin \
    -fno-exceptions \
    -fno-unwind-tables \
    -I . \
    -I include \
    -I src \
    -I vendor/fundamental/include \
    -DFUN_VERSION_STRING=\"$FUN_VERSION\" \
    -DFUN_FUNDAMENTAL_VERSION_STRING=\"$FUN_FUNDAMENTAL_VERSION\" \
    arch/build/linux-amd64/detector.c \
    arch/build/linux-amd64/executor.c \
    arch/build/linux-amd64/generator.c \
    arch/build/linux-amd64/platform.c \
    arch/package/linux-amd64/copy.c \
    src/build/config.c \
    src/build/detector.c \
    src/build/executor.c \
    src/build/generator.c \
    src/cli/cli.c \
    src/commands/cmd_add.c \
    src/commands/cmd_build.c \
    src/commands/cmd_clean.c \
    src/commands/cmd_help.c \
    src/commands/cmd_init.c \
    src/commands/cmd_install.c \
    src/commands/cmd_list.c \
    src/commands/cmd_remove.c \
    src/commands/cmd_test.c \
    src/commands/cmd_test_add.c \
    src/commands/cmd_update.c \
    src/commands/cmd_version.c \
    src/main.c \
    src/package/copy.c \
    src/package/dependency.c \
    src/package/git.c \
    src/package/github.c \
    src/package/manifest.c \
    src/package/marker.c \
    src/package/spec.c \
    src/test/discovery.c \
    src/test/module_map.c \
    src/test/reporter.c \
    src/test/runner.c \
    src/test/scaffolder.c \
    src/tokenizer/lexer.c \
    src/tokenizer/tokenizer.c \
    vendor/fundamental/arch/async/linux-amd64/async.c \
    vendor/fundamental/arch/config/linux-amd64/env.c \
    vendor/fundamental/arch/config/linux-amd64/iniReplace.c \
    vendor/fundamental/arch/console/linux-amd64/console.c \
    vendor/fundamental/arch/file/linux-amd64/fileAppend.c \
    vendor/fundamental/arch/file/linux-amd64/fileHandle.c \
    vendor/fundamental/arch/file/linux-amd64/fileLock.c \
    vendor/fundamental/arch/file/linux-amd64/fileNotification.c \
    vendor/fundamental/arch/file/linux-amd64/fileRead.c \
    vendor/fundamental/arch/file/linux-amd64/fileReadMmap.c \
    vendor/fundamental/arch/file/linux-amd64/fileReadRing.c \
    vendor/fundamental/arch/file/linux-amd64/fileWrite.c \
    vendor/fundamental/arch/file/linux-amd64/fileWriteMmap.c \
    vendor/fundamental/arch/file/linux-amd64/fileWriteRing.c \
    vendor/fundamental/arch/filesystem/linux-amd64/directory.c \
    vendor/fundamental/arch/filesystem/linux-amd64/file_create.c \
    vendor/fundamental/arch/filesystem/linux-amd64/file_exists.c \
    vendor/fundamental/arch/filesystem/linux-amd64/file_size.c \
    vendor/fundamental/arch/filesystem/linux-amd64/path.c \
    vendor/fundamental/arch/gguf/linux-amd64/mmap.c \
    vendor/fundamental/arch/logging/linux-amd64/logging.c \
    vendor/fundamental/arch/math/linux-amd64/cpu_features.c \
    vendor/fundamental/arch/memory/linux-amd64/memory.c \
    vendor/fundamental/arch/network/linux-amd64/network.c \
    vendor/fundamental/arch/network/server/linux-amd64/server.c \
    vendor/fundamental/arch/platform/linux-amd64/platform.c \
    vendor/fundamental/arch/process/linux-amd64/process.c \
    vendor/fundamental/arch/shutdown/linux-amd64/atomic.c \
    vendor/fundamental/arch/signals/linux-amd64/signal.c \
    vendor/fundamental/arch/startup/linux-amd64/linux.c \
    vendor/fundamental/arch/sync/linux-amd64/sync.c \
    vendor/fundamental/arch/thread_pool/linux-amd64/thread_pool.c \
    vendor/fundamental/arch/timing/linux-amd64/timing.c \
    vendor/fundamental/arch/tls/linux-amd64/tls.c \
    vendor/fundamental/src/archive/extract.c \
    vendor/fundamental/src/archive/tar.c \
    vendor/fundamental/src/array/array.c \
    vendor/fundamental/src/async/async.c \
    vendor/fundamental/src/bignumber/bignumber.c \
    vendor/fundamental/src/compression/adler32.c \
    vendor/fundamental/src/compression/compression.c \
    vendor/fundamental/src/compression/crc32.c \
    vendor/fundamental/src/compression/gzip.c \
    vendor/fundamental/src/compression/inflate.c \
    vendor/fundamental/src/compression/zlib.c \
    vendor/fundamental/src/compute/compute_graph.c \
    vendor/fundamental/src/config/cliParser.c \
    vendor/fundamental/src/config/config.c \
    vendor/fundamental/src/config/iniParser.c \
    vendor/fundamental/src/config/iniWriter.c \
    vendor/fundamental/src/console/console.c \
    vendor/fundamental/src/crypto/aes.c \
    vendor/fundamental/src/crypto/aes_gcm.c \
    vendor/fundamental/src/crypto/ec_p256.c \
    vendor/fundamental/src/crypto/ec_p384.c \
    vendor/fundamental/src/crypto/hmac.c \
    vendor/fundamental/src/crypto/pem.c \
    vendor/fundamental/src/crypto/rsa.c \
    vendor/fundamental/src/crypto/sha256.c \
    vendor/fundamental/src/crypto/sha384.c \
    vendor/fundamental/src/crypto/tls_root_certs.c \
    vendor/fundamental/src/crypto/x509.c \
    vendor/fundamental/src/dns/dns.c \
    vendor/fundamental/src/filesystem/directory.c \
    vendor/fundamental/src/filesystem/file_create.c \
    vendor/fundamental/src/filesystem/file_exists.c \
    vendor/fundamental/src/filesystem/file_size.c \
    vendor/fundamental/src/filesystem/path.c \
    vendor/fundamental/src/filesystem/walk.c \
    vendor/fundamental/src/gguf/gguf.c \
    vendor/fundamental/src/gguf/gguf_dequant.c \
    vendor/fundamental/src/hashmap/hashmap.c \
    vendor/fundamental/src/http/http.c \
    vendor/fundamental/src/json/tokenizer.c \
    vendor/fundamental/src/logging/logging.c \
    vendor/fundamental/src/math/math_init.c \
    vendor/fundamental/src/math/math_kernels.c \
    vendor/fundamental/src/math/math_scalar.c \
    vendor/fundamental/src/network/network.c \
    vendor/fundamental/src/network/server/server.c \
    vendor/fundamental/src/object-pool/object-pool.c \
    vendor/fundamental/src/platform/platform.c \
    vendor/fundamental/src/process/process.c \
    vendor/fundamental/src/random/random.c \
    vendor/fundamental/src/rbtree/rbtree.c \
    vendor/fundamental/src/set/set.c \
    vendor/fundamental/src/shutdown/shutdown.c \
    vendor/fundamental/src/startup/startup.c \
    vendor/fundamental/src/stream/streamFromFile.c \
    vendor/fundamental/src/stream/streamFromMemory.c \
    vendor/fundamental/src/stream/streamRead.c \
    vendor/fundamental/src/string/stringConversion.c \
    vendor/fundamental/src/string/stringOperations.c \
    vendor/fundamental/src/string/stringTemplate.c \
    vendor/fundamental/src/string/stringValidation.c \
    vendor/fundamental/src/thread_pool/thread_pool.c \
    vendor/fundamental/src/tls/tls_default_roots.c \
    vendor/fundamental/src/tls/tls_handshake.c \
    vendor/fundamental/src/tls/tls_keys.c \
    vendor/fundamental/src/tls/tls_prf.c \
    vendor/fundamental/src/tls/tls_record.c \
    vendor/fundamental/src/tls/tls_roots.c \
    vendor/fundamental/src/trace/trace.c \
    vendor/fundamental/src/tsv/tsv.c \
    build/math_avx2_vector.o \
    build/math_avx512_vector.o \
    -o build/fun-linux-amd64

strip --strip-unneeded build/fun-linux-amd64
echo "Build complete: build/fun-linux-amd64"
