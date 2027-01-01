#!/usr/bin/env bash
# Verify that <tag-commit> is a genuine release version commit for <released-commit>
# and <version>: exactly one parent equal to the released commit, subject
# `Release vX.Y.Z [skip release]`, tree equal to the parent tree with fun.ini's
# blob replaced by the parent's fun.ini rewritten to version X.Y.Z (preserving
# mode/type and every other tree entry). A no-op rewrite (parent fun.ini already
# has the planned version) therefore yields a tree identical to the parent and is
# accepted, while extra/removed files, wrong fun.ini content, wrong subject or
# wrong parent are rejected.
#
# usage: release-version-commit.sh <released-commit> <version> <tag-commit>
set -euo pipefail

[ "$#" -eq 3 ] || exit 1
released="$1"
version="$2"
tag_commit="$3"

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
set_version_script="$script_dir/set-fun-ini-version.sh"
[ -f "$set_version_script" ] || exit 1

is_sha() {
    [[ "$1" =~ ^([0-9a-f]{40}|[0-9a-f]{64})$ ]]
}

is_sha "$released" || exit 1
is_sha "$tag_commit" || exit 1
[[ "$version" =~ ^[0-9]{1,18}\.[0-9]{1,18}\.[0-9]{1,18}$ ]] || exit 1

git cat-file -e "${released}^{commit}" 2>/dev/null || exit 1
git cat-file -e "${tag_commit}^{commit}" 2>/dev/null || exit 1

parents_line="$(git rev-list --parents -n 1 "$tag_commit" 2>/dev/null || true)"
read -r -a parent_fields <<< "$parents_line"
[ "${#parent_fields[@]}" -eq 2 ] || exit 1
[ "${parent_fields[1]}" = "$released" ] || exit 1

subject="$(git log -1 --format=%s "$tag_commit" 2>/dev/null || true)"
[ "$subject" = "Release v$version [skip release]" ] || exit 1

tmp="$(mktemp "${TMPDIR:-/tmp}/release-version-commit.XXXXXX")"
trap 'rm -f "$tmp"' EXIT
git show "${released}:fun.ini" > "$tmp" 2>/dev/null || exit 1
bash "$set_version_script" "$tmp" "$version" >/dev/null 2>&1 || exit 1
expected_blob="$(git hash-object "$tmp" 2>/dev/null || true)"
[ -n "$expected_blob" ] || exit 1

parent_listing="$(git ls-tree "$released" 2>/dev/null)" || exit 1
tag_listing="$(git ls-tree "$tag_commit" 2>/dev/null)" || exit 1

expected_listing=""
first_line=1
found=0
while IFS=$'\t' read -r meta path; do
    [ -n "$meta" ] || continue
    if [ "$first_line" -eq 0 ]; then
        expected_listing+=$'\n'
    fi
    first_line=0
    if [ "$path" = "fun.ini" ]; then
        read -r mode type sha <<< "$meta" || exit 1
        [ "$type" = "blob" ] || exit 1
        expected_listing+="$(printf '%s %s %s\t%s' "$mode" "$type" "$expected_blob" "$path")"
        found=1
    else
        expected_listing+="$meta"$'\t'"$path"
    fi
done <<< "$parent_listing"
[ "$found" -eq 1 ] || exit 1
[ "$tag_listing" = "$expected_listing" ] || exit 1

exit 0
