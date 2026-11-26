#!/bin/sh
# Check that the built core archive is freestanding: it may call only memcpy, memset, memmove and
# the stack protector, and it may hold no writable global state (no .data, .bss or common symbols).
#
# Usage: tools/check_freestanding.sh <path/to/libfcp_core.a>
# Run it on a non-sanitized build: sanitizers add their own runtime calls.
set -eu

if [ $# -ne 1 ] || [ ! -f "$1" ]; then
    echo "usage: $0 <path/to/libfcp_core.a>" >&2
    exit 2
fi
lib=$1
status=0

# Mach-O prefixes C symbols with one underscore.
if [ "$(uname -s)" = Darwin ]; then strip='s/^_//'; else strip='s/^//'; fi

undefined=$(nm -u "$lib" | grep -v -e ':$' -e '^$' | sed "$strip" | sort -u)
for sym in $undefined; do
    case $sym in
    memcpy | memset | memmove | __stack_chk_fail | __stack_chk_guard) ;;
    *)
        echo "freestanding: $lib calls $sym, which the core may not use"
        status=1
        ;;
    esac
done

# Section table: "Idx Name Size ..." in both GNU objdump and llvm-objdump.
writable=$(objdump -h "$lib" | awk '
    $1 ~ /^[0-9]+$/ {
        name = $2; size = $3
        if (name ~ /^\.data\.rel\.ro/) next
        if (name ~ /^(\.data|\.bss|\.tdata|\.tbss)(\..*)?$/ ||
            name ~ /^__(data|bss|common|thread_data|thread_bss|thread_vars)$/) {
            if (size !~ /^0+$/) print name " (" size " bytes, hex)"
        }
    }')
if [ -n "$writable" ]; then
    echo "freestanding: $lib has writable global state:"
    echo "$writable"
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "ok   $lib is freestanding (undefined: ${undefined:-none})" | tr '\n' ' '
    echo
fi
exit "$status"
