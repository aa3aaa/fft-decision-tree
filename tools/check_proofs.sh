#!/bin/sh
# Run z3 on every file in proofs/z3/ and compare each answer with the one the file expects.
#
# Each (check-sat) has a line "; expect: unsat" (a lemma: no counterexample exists) or "; expect: sat"
# (a control: the premises can be met, or the lemma fails without one of them) above it. Every file
# must hold at least one of each, so a file whose premises contradict each other cannot pass. A
# timeout, an "unknown", an error or a missing answer fails.
#
# A proof about a number that the core no longer uses proves nothing, so every constant marked
# "; = NAME" is compared with the macro NAME in core/plan.h or include/fcp/fcp.h, by the C compiler.
#
# Usage: tools/check_proofs.sh      (Z3 selects z3, CC the C compiler; default z3 and cc)
set -eu
LC_ALL=C
export LC_ALL
root=$(cd "$(dirname "$0")/.." && pwd)
Z3=${Z3:-z3}
CC=${CC:-cc}
limit=120 # seconds per file

command -v "$Z3" >/dev/null 2>&1 || {
    echo "check_proofs.sh: needs z3 (Z3=$Z3)" >&2
    exit 2
}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/fcp-proofs.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

bad=0
fail() {
    echo "check_proofs.sh: $1" >&2
    bad=1
}
files=0
lemmas=0
controls=0
: >"$tmp/constants"
for f in "$root"/proofs/z3/*.smt2; do
    [ -f "$f" ] || continue
    name=${f##*/}
    files=$((files + 1))
    sed -n 's/^; expect: \(.*\)$/\1/p' "$f" >"$tmp/want"
    # Every query has its own expectation: the two alternate, in this order, and nothing else is either.
    if ! grep -oE '^; expect: (sat|unsat)$|\(check-sat[^)]*\)|^; expect:.*' "$f" |
        awk '/^; expect: (sat|unsat)$/ { if (open) exit 1; open = 1; n++; next }
             $0 == "(check-sat)" { if (!open) exit 1; open = 0; next }
             { exit 1 }
             END { if (open || n == 0) exit 1 }'; then
        fail "$name: the expectations and the queries do not pair up"
        continue
    fi
    u=$(grep -cx unsat "$tmp/want" || true)
    s=$(grep -cx sat "$tmp/want" || true)
    if [ "$u" -eq 0 ] || [ "$s" -eq 0 ]; then
        fail "$name: needs a lemma (unsat) and a control (sat), and has $u and $s"
    fi
    "$Z3" -smt2 "-T:$limit" "$f" >"$tmp/got" 2>&1 || true
    if ! cmp -s "$tmp/want" "$tmp/got"; then
        fail "$name: z3 does not give the expected answers (expected, then got):"
        paste "$tmp/want" "$tmp/got" | sed 's/^/  /' >&2
    fi
    lemmas=$((lemmas + u))
    controls=$((controls + s))
    sed -n 's/^(define-fun [A-Za-z0-9_]* () Int \([0-9]*\)) *; = \([A-Z0-9_]*\)$/\1 \2 '"$name"'/p' "$f" >"$tmp/c"
    if [ "$(grep -c '; = ' "$f" || true)" -ne "$(wc -l <"$tmp/c")" ]; then
        fail "$name: a line with '; = ' does not read as a constant"
    fi
    cat "$tmp/c" >>"$tmp/constants"
done
if [ "$files" -eq 0 ]; then
    fail "no file in proofs/z3"
fi
if [ ! -s "$tmp/constants" ]; then
    fail "no constant is tied to the core's headers"
fi

{
    echo '#include <stdint.h>'
    echo '#include "fcp/fcp.h"'
    echo '#include "plan.h"'
    while read -r value macro name; do
        echo "_Static_assert((${macro}) == UINT64_C(${value}), \"${name}: ${macro} is not ${value}\");"
    done <"$tmp/constants"
} >"$tmp/constants.c"
if ! "$CC" -std=c17 -fsyntax-only -I"$root/include" -I"$root/core" "$tmp/constants.c" >"$tmp/cc" 2>&1; then
    fail "a constant in proofs/z3 is not the one in the core's headers:"
    grep -E 'error' "$tmp/cc" | sed 's/^/  /' >&2
fi

if [ "$bad" -ne 0 ]; then
    exit 1
fi
echo "ok   proofs ($files files, $lemmas lemmas and $controls controls, $(wc -l <"$tmp/constants" | tr -d ' ') constants, $("$Z3" --version))"
