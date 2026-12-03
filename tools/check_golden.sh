#!/bin/sh
# Once plan format v1 is frozen, its golden files only grow (core_tests/golden/README.md): a blob or a
# vector file never changes or goes away, and neither does its row in MANIFEST.tsv. README.md may be
# reworded, and nothing is checked while docs/format.md calls the format a draft.
#
# The index is compared with the commit that froze the format, the first one whose docs/format.md says
# "Status: **frozen", and with every release tag (v*) since, which holds what was added later. So a
# later edit of the status line turns nothing off, and a change that is taken back passes. It needs the
# whole history, and the tags.
#
# Usage: tools/check_golden.sh
set -eu
cd "$(git rev-parse --show-toplevel)"
LC_ALL=C
export LC_ALL
dir=core_tests/golden

if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
    echo "check_golden.sh: a shallow clone does not hold the commit that froze the format" >&2
    exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/fcp-golden.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

git log --reverse --format=%H -S'Status: **frozen' -- docs/format.md >"$tmp/log"
freeze=$(head -n 1 "$tmp/log")
if [ -z "$freeze" ]; then
    # Another wording of the status would turn this check off for good.
    if ! git show ":docs/format.md" | grep -q -F -e 'Status: **draft' -e 'Status: **frozen'; then
        echo 'check_golden.sh: docs/format.md says neither "Status: **draft" nor "Status: **frozen"' >&2
        exit 1
    fi
    echo "ok   golden files (format v1 is not frozen yet)"
    exit 0
fi
if ! git show ":$dir/MANIFEST.tsv" >"$tmp/manifest"; then
    echo "check_golden.sh: $dir/MANIFEST.tsv is gone" >&2
    exit 1
fi
sort "$tmp/manifest" >"$tmp/rows"

bad=0
tags=$(git tag --list 'v*' --merged HEAD --contains "$freeze")
for base in "$freeze" $tags; do
    # Every file of base that the index lacks or holds differently; a new file is no difference here.
    git diff --cached --no-renames --no-ext-diff --diff-filter=a --name-only "$base" -- "$dir" >"$tmp/diff"
    grep -vxF -e "$dir/README.md" -e "$dir/MANIFEST.tsv" "$tmp/diff" >"$tmp/files" || true
    git show "$base:$dir/MANIFEST.tsv" >"$tmp/base"
    sort "$tmp/base" | comm -23 - "$tmp/rows" | cut -f1 >"$tmp/lost"
    if [ -s "$tmp/files" ] || [ -s "$tmp/lost" ]; then
        bad=1
        echo "check_golden.sh: since $base, where these were frozen:" >&2
        sed 's/^/  changed or gone: /' "$tmp/files" >&2
        sed 's/^/  manifest row changed or gone: /' "$tmp/lost" >&2
    fi
done
if [ "$bad" -ne 0 ]; then
    echo "A change of meaning needs a new version of the format; see $dir/README.md." >&2
    exit 1
fi
echo "ok   golden files (unchanged since the freeze, $freeze)"
