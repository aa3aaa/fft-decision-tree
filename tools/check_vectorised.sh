#!/bin/sh
# Check that the release core's codelets are vectorised: M1's exit criterion "objdump shows
# fmla.2d", narrowed to the code the plans run. Every out-of-place codelet fcp_dft<r>_<dir>_<tw>
# (r in 2 3 4 5 7 8 16, dir fwd or inv, tw none, in or out: 42 functions) must be present and
# hold at least one AArch64 .2d instruction, its unit-stride batch loop. The exception is radix
# 16 with output twiddles, left scalar by tools/gen_codelets.py (its vectorised loop needs a
# stack frame over the core's 1024-byte limit). Radices 2, 4 and 8 without twiddles have no
# multiply, so the check asks for .2d, not fmla.2d.
#
# Usage: tools/check_vectorised.sh <libfcp_core.a>     disassembles it with objdump
#        tools/check_vectorised.sh --text <file>       reads objdump -d output (self-tests)
# Run it on the release build (-O3): the dev build is not vectorised.
set -eu
LC_ALL=C
export LC_ALL

if [ $# -eq 2 ] && [ "$1" = --text ]; then
    [ -f "$2" ] || {
        echo "check_vectorised: cannot read $2" >&2
        exit 2
    }
    dis=$(cat "$2")
elif [ $# -eq 1 ] && [ -f "$1" ]; then
    dis=$(objdump -d --no-show-raw-insn "$1") || {
        echo "check_vectorised: objdump failed on $1" >&2
        exit 2
    }
else
    echo "usage: $0 <libfcp_core.a> | --text <objdump output>" >&2
    exit 2
fi

# "name count" for every out-of-place codelet function in the disassembly.
counts=$(printf '%s\n' "$dis" | awk '
    /^[0-9a-f]+ <_?fcp_dft[0-9]+_(fwd|inv)_(none|in|out)>:$/ {
        cur = $2; sub(/^<_?/, "", cur); sub(/>:$/, "", cur); n[cur] += 0; next
    }
    /^[0-9a-f]+ <.*>:$/ { cur = ""; next }
    cur != "" && /\.2d([^0-9a-z]|$)/ { n[cur]++ }
    END { for (f in n) print f, n[f] }')

status=0
for r in 2 3 4 5 7 8 16; do
    for dir in fwd inv; do
        for tw in none in out; do
            f="fcp_dft${r}_${dir}_${tw}"
            c=$(printf '%s\n' "$counts" | awk -v f="$f" '$1 == f { print $2 }')
            if [ -z "$c" ]; then
                echo "FAIL $f: not in the archive"
                status=1
            elif [ "$r" = 16 ] && [ "$tw" = out ]; then
                : # scalar by design (see above)
            elif [ "$c" -eq 0 ]; then
                echo "FAIL $f: no .2d instruction (its batch loop is not vectorised)"
                status=1
            fi
        done
    done
done
[ "$status" -eq 0 ] && echo "ok   every out-of-place codelet but dft16 *_out has .2d instructions"
exit "$status"
