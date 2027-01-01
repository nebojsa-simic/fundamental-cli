#!/usr/bin/env bash
# Rewrite the existing `version` line in fun.ini to `version = X.Y.Z`,
# preserving every other byte (including line endings and any missing final newline).
# Pure bash I/O: no awk/sed so CRLF bytes survive on Git Bash (MSYS text mode) too.
set -euo pipefail

usage() {
    echo "usage: $0 <file> <version>" >&2
    exit 1
}

[ "$#" -eq 2 ] || usage
file="$1"
version="$2"

if ! [[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "error: invalid version '$version' (expected X.Y.Z)" >&2
    exit 1
fi

[ -f "$file" ] || { echo "error: file not found: $file" >&2; exit 1; }
[ -r "$file" ] || { echo "error: file not readable: $file" >&2; exit 1; }

tmp="$(mktemp "${TMPDIR:-/tmp}/set-fun-ini-version.XXXXXX")"
trap 'rm -f "$tmp"' EXIT
: > "$tmp"

cr="$(printf '\r')"
found=0

exec 3< "$file"
while :; do
    line=""
    had_newline=0
    if IFS= read -r -u 3 line; then
        had_newline=1
    else
        [ -n "$line" ] || break
    fi

    line_body="$line"
    had_cr=0
    if [ -n "$line_body" ] && [ "${line_body: -1}" = "$cr" ]; then
        line_body="${line_body%$cr}"
        had_cr=1
    fi

    if [[ "$line_body" =~ ^[[:space:]]*version[[:space:]]*= ]]; then
        found=1
        replacement="version = $version"
        if [ "$had_cr" -eq 1 ]; then
            replacement="${replacement}${cr}"
        fi
        printf '%s' "$replacement" >> "$tmp"
    else
        printf '%s' "$line" >> "$tmp"
    fi

    if [ "$had_newline" -eq 1 ]; then
        printf '\n' >> "$tmp"
    fi
done
exec 3<&-

if [ "$found" -ne 1 ]; then
    echo "error: no version line found in $file" >&2
    exit 1
fi

cat "$tmp" > "$file"
