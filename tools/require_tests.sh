#!/bin/sh
# Fail unless a ctest preset registers each named test. A null control that silently drops out
# of the test list (an option overridden after option(), a renamed test) leaves ctest green, so
# CI names the canaries it expects.
#
# Usage: tools/require_tests.sh <test-preset> <test-name>...
set -eu
if [ $# -lt 2 ]; then
    echo "usage: $0 <test-preset> <test-name>..." >&2
    exit 2
fi
preset=$1
shift
list=$(ctest --preset "$preset" -N) || {
    echo "require_tests: ctest --preset $preset -N failed" >&2
    exit 2
}
# "  Test #12: name", and " (Disabled)" after the name of a test that would not run. A name is
# compared as it stands: as a pattern, the dot of ExitM2.Checks would match any character.
names=$(printf '%s\n' "$list" | sed -n 's/^ *Test *#[0-9]*: //p')
status=0
for t in "$@"; do
    if ! printf '%s\n' "$names" | grep -q -x -F -e "$t"; then
        echo "FAIL ctest preset $preset does not register $t: its null control is gone"
        status=1
    fi
done
[ "$status" -eq 0 ] && echo "ok   ctest preset $preset registers: $*"
exit "$status"
