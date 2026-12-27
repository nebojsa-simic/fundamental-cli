#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_ROOT="$SCRIPT_DIR/../fundamental"
DST_ROOT="$SCRIPT_DIR/vendor/fundamental"

TREES=(arch src include .opencode/skills)

for rel in "${TREES[@]}"; do
    if [ ! -d "$SRC_ROOT/$rel" ]; then
        echo "Error: missing source directory: $SRC_ROOT/$rel" >&2
        exit 1
    fi
done

for rel in "${TREES[@]}"; do
    mkdir -p "$DST_ROOT/$rel"
    cp -r "$SRC_ROOT/$rel/." "$DST_ROOT/$rel/"
done

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

for rel in "${TREES[@]}"; do
    find "$SRC_ROOT/$rel" -type d -print0 > "$TMP_DIR/dirs" || {
        echo "Error: failed to enumerate source directories in $rel" >&2
        exit 1
    }
    find "$SRC_ROOT/$rel" -type f -print0 > "$TMP_DIR/files" || {
        echo "Error: failed to enumerate source files in $rel" >&2
        exit 1
    }

    while IFS= read -r -d '' src_dir; do
        suffix="${src_dir#"$SRC_ROOT/$rel"}"
        dst_dir="$DST_ROOT/$rel$suffix"
        if [ ! -d "$dst_dir" ]; then
            echo "Error: missing destination directory: $dst_dir" >&2
            exit 1
        fi
    done < "$TMP_DIR/dirs"

    while IFS= read -r -d '' src_file; do
        suffix="${src_file#"$SRC_ROOT/$rel"}"
        dst_file="$DST_ROOT/$rel$suffix"
        if [ ! -f "$dst_file" ]; then
            echo "Error: missing destination file: $dst_file" >&2
            exit 1
        fi
        if ! cmp -s "$src_file" "$dst_file"; then
            echo "Error: content mismatch at destination file: $dst_file" >&2
            exit 1
        fi
    done < "$TMP_DIR/files"
done

echo "Vendored fundamental into vendor/fundamental"
