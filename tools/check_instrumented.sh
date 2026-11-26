#!/bin/sh
# Check that every member of a static archive was built with a sanitizer: each member must
# reference every symbol given (for example __asan_init). The canaries prove the toolchain reports
# bugs; this proves the code under test was instrumented too, so a per-target flag change that
# strips the core's instrumentation cannot pass unnoticed.
#
# Usage: tools/check_instrumented.sh <archive.a> <symbol>...
set -eu

if [ $# -lt 2 ] || [ ! -f "$1" ]; then
    echo "usage: $0 <archive.a> <symbol>..." >&2
    exit 2
fi
lib=$1
shift

# Mach-O prefixes C symbols with one underscore.
if [ "$(uname -s)" = Darwin ]; then strip=1; else strip=0; fi

members=$(ar t "$lib" | grep -v -e '^__\.SYMDEF' -e '^/' -e '^$') || {
    echo "instrumented: ar cannot read $lib" >&2
    exit 2
}
if [ -z "$members" ]; then
    echo "instrumented: $lib has no members" >&2
    exit 2
fi
syms=$(nm -A -P "$lib") || {
    echo "instrumented: nm cannot read $lib" >&2
    exit 2
}

status=0
for want in "$@"; do
    have=$(printf '%s\n' "$syms" | awk -v want="$want" -v strip="$strip" '
        NF >= 3 {
            m = $1; sub(/^.*\[/, "", m); sub(/\]:$/, "", m)
            n = $2; if (strip) sub(/^_/, "", n)
            if (n == want) print m
        }' | sort -u)
    for m in $members; do
        if ! printf '%s\n' "$have" | grep -q -x -F "$m"; then
            echo "FAIL $lib member $m does not reference $want: it was built without the sanitizer"
            status=1
        fi
    done
done
if [ "$status" -eq 0 ]; then
    echo "ok   every member of $(basename "$lib") references: $*"
fi
exit "$status"
