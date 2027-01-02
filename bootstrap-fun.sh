#!/bin/bash
# Bootstrap the released fun binary matching root fun.ini, then install dependencies.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$REPO_ROOT"

MANIFEST="$REPO_ROOT/fun.ini"
if [ ! -f "$MANIFEST" ] || [ ! -r "$MANIFEST" ]; then
    echo "Error: fun.ini not found or unreadable: $MANIFEST" >&2
    exit 1
fi

read_manifest_value() {
    local key="$1" line value
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line%$'\r'}"
        if [[ "$line" =~ ^[[:space:]]*${key}[[:space:]]*= ]]; then
            value="${line#*=}"
            value="${value#"${value%%[![:space:]]*}"}"
            value="${value%"${value##*[![:space:]]}"}"
            if [ "${#value}" -ge 2 ] && [[ "$value" == \"*\" ]]; then
                value="${value:1:${#value}-2}"
            fi
            printf '%s' "$value"
            return 0
        fi
    done < "$MANIFEST"
    return 1
}

VERSION="$(read_manifest_value version || true)"

if [ -z "$VERSION" ]; then
    echo "Error: missing version in fun.ini" >&2
    exit 1
fi
if [[ ! "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Error: invalid version '$VERSION' in fun.ini (expected X.Y.Z)" >&2
    exit 1
fi

BASE_URL="${FUN_BOOTSTRAP_BASE_URL:-https://github.com/nebojsa-simic/fundamental-cli/releases/download}"
case "$BASE_URL" in
    http://*|https://*) ;;
    *)
        echo "Error: invalid FUN_BOOTSTRAP_BASE_URL (expected http:// or https://)" >&2
        exit 1
        ;;
esac
BASE_URL="${BASE_URL%/}"
RELEASE_BASE="$BASE_URL/v${VERSION}"

ASSET="fun-linux-amd64"
BINARY_TMP=""
CHECKSUM_TMP=""
VERSION_TMP=""
cleanup() {
    [ -n "${BINARY_TMP:-}" ] && rm -f -- "$BINARY_TMP"
    [ -n "${CHECKSUM_TMP:-}" ] && rm -f -- "$CHECKSUM_TMP"
    [ -n "${VERSION_TMP:-}" ] && rm -f -- "$VERSION_TMP"
    return 0
}
trap cleanup EXIT

BINARY_TMP="$(mktemp "$REPO_ROOT/.fun-bootstrap-binary.XXXXXX")"
CHECKSUM_TMP="$(mktemp "$REPO_ROOT/.fun-bootstrap-checksum.XXXXXX")"

if ! curl -fSL -o "$BINARY_TMP" "$RELEASE_BASE/$ASSET"; then
    echo "Error: failed to download $RELEASE_BASE/$ASSET" >&2
    exit 1
fi
if ! curl -fSL -o "$CHECKSUM_TMP" "$RELEASE_BASE/$ASSET.sha256"; then
    echo "Error: failed to download $RELEASE_BASE/$ASSET.sha256" >&2
    exit 1
fi

EXPECTED=""
if ! IFS=$' \t\r\n' read -r EXPECTED _ < "$CHECKSUM_TMP"; then
    EXPECTED="${EXPECTED:-}"
fi
if [[ ! "$EXPECTED" =~ ^[0-9a-fA-F]{64}$ ]]; then
    echo "Error: malformed checksum file: $RELEASE_BASE/$ASSET.sha256" >&2
    exit 1
fi
EXPECTED="$(printf '%s' "$EXPECTED" | tr 'A-F' 'a-f')"
rm -f -- "$CHECKSUM_TMP"
CHECKSUM_TMP=""

ACTUAL_LINE="$(sha256sum "$BINARY_TMP")" || {
    echo "Error: failed to compute SHA-256 for $ASSET" >&2
    exit 1
}
ACTUAL="${ACTUAL_LINE%% *}"
ACTUAL="$(printf '%s' "$ACTUAL" | tr 'A-F' 'a-f')"
if [ "$ACTUAL" != "$EXPECTED" ]; then
    echo "Error: SHA-256 mismatch for $ASSET (expected $EXPECTED, got $ACTUAL)" >&2
    exit 1
fi

chmod +x "$BINARY_TMP"
mv -f -- "$BINARY_TMP" "$REPO_ROOT/fun"
BINARY_TMP=""

if ! (cd "$REPO_ROOT" && ./fun install); then
    echo "Error: fun install failed" >&2
    exit 1
fi

# Compatibility fallback: older released fun binaries do not write
# vendor/<name>/VERSION. Derive it only from a strict pinned GitHub dependency.
VERSION_FILE="$REPO_ROOT/vendor/fundamental/VERSION"
if [ -d "$REPO_ROOT/vendor/fundamental" ] && [ ! -e "$VERSION_FILE" ]; then
    DEP_SPEC="$(read_manifest_value fundamental || true)"
    if [[ "$DEP_SPEC" =~ ^github://[A-Za-z0-9._-]+/[A-Za-z0-9._-]+@([A-Za-z0-9._+/-]+)#sha256=[0-9a-fA-F]{64}$ ]]; then
        RESOLVED_VERSION="${BASH_REMATCH[1]}"
        if [ "$RESOLVED_VERSION" != "latest" ] && [ "${#RESOLVED_VERSION}" -le 255 ]; then
            if [[ "$RESOLVED_VERSION" =~ ^[0-9a-fA-F]{40}$ ]]; then
                RESOLVED_VERSION="$(printf '%s' "$RESOLVED_VERSION" | tr 'A-F' 'a-f')"
            fi
            VERSION_TMP="$(mktemp "$REPO_ROOT/vendor/fundamental/.fun-bootstrap-version.XXXXXX")"
            printf '%s\n' "$RESOLVED_VERSION" > "$VERSION_TMP"
            mv -f -- "$VERSION_TMP" "$VERSION_FILE"
            VERSION_TMP=""
        fi
    fi
fi
