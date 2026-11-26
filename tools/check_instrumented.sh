#!/bin/sh
# Check that every member of a static archive was built with a sanitizer: each member must
# reference every symbol given (for example __asan_init). A symbol written as code:NAME is required
# only from members that define a function of their own, because coverage hooks such as
# __sanitizer_cov_8bit_counters_init are emitted only for code (a member holding only a constant
# table has none). The canaries prove the toolchain reports bugs; this proves the code under test
# was instrumented too, so a per-target flag change that strips ASan, MSan or coverage from the
# core cannot pass unnoticed. (UBSan leaves no symbol in code it has nothing to check;
# core/san_probe.c and its canaries cover the core's UBSan flags.)
#
# Usage: tools/check_instrumented.sh <archive.a> [code:]<symbol>...
set -eu
LC_ALL=C
export LC_ALL

if [ $# -lt 2 ] || [ ! -f "$1" ]; then
    echo "usage: $0 <archive.a> [code:]<symbol>..." >&2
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
# nm labels symbols by member name, so two members with one name cannot be told apart.
dups=$(printf '%s\n' "$members" | sort | uniq -d)
if [ -n "$dups" ]; then
    echo "instrumented: $lib has more than one member named:" $dups "(it cannot be checked)" >&2
    exit 2
fi
# POSIX format with -A: "archive[member]: name type value size". The archive path may contain
# spaces, so the member and the fields are taken from after the "[member]: " prefix.
syms=$(nm -A -P "$lib" | awk -v strip="$strip" '
    match($0, /\[[^]]*\]: /) {
        m = substr($0, RSTART + 1, RLENGTH - 4)
        rest = substr($0, RSTART + RLENGTH)
        split(rest, f, " ")
        n = f[1]; if (strip) sub(/^_/, "", n)
        print m "\t" n "\t" f[2]
    }') || {
    echo "instrumented: nm cannot read $lib" >&2
    exit 2
}
# Members with code of their own: functions (T, t, and W for an ELF weak function) other than
# those the sanitizers generate (ASan gives even a data-only member a module constructor) and
# assembler-local labels.
with_code=$(printf '%s\n' "$syms" | awk -F '\t' '
    $3 ~ /^[TtW]$/ && $2 !~ /^(asan|msan|hwasan|tsan|sancov)\./ && $2 !~ /^ltmp[0-9]+$/ &&
        $2 !~ /^__(asan|msan|sanitizer)_/ { print $1 }' | sort -u)

status=0
for spec in "$@"; do
    want=${spec#code:}
    have=$(printf '%s\n' "$syms" | awk -F '\t' -v want="$want" '$2 == want { print $1 }' | sort -u)
    printf '%s\n' "$members" | while IFS= read -r m; do
        if [ "$spec" != "$want" ] && ! printf '%s\n' "$with_code" | grep -q -x -F "$m"; then
            continue
        fi
        if ! printf '%s\n' "$have" | grep -q -x -F "$m"; then
            echo "FAIL $lib member $m does not reference $want: it was built without the sanitizer"
        fi
    done >"${TMPDIR:-/tmp}/fcp-instr.$$"
    if [ -s "${TMPDIR:-/tmp}/fcp-instr.$$" ]; then
        cat "${TMPDIR:-/tmp}/fcp-instr.$$"
        status=1
    fi
    rm -f "${TMPDIR:-/tmp}/fcp-instr.$$"
done
if [ "$status" -eq 0 ]; then
    echo "ok   every member of $(basename "$lib") references: $*"
fi
exit "$status"
