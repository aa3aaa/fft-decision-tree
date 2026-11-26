#!/bin/sh
# Run every fuzz target in a build for a fixed time, and check that the canary still crashes.
#
# Usage: tools/run_fuzzers.sh <build-dir> <seconds-per-target>
#
# fuzz_canary must die with an ASan heap-buffer-overflow report: if it runs clean, the build has
# lost its sanitizer and a clean run of the real targets would mean nothing. Every other target
# must run clean. Crash inputs are written to <build-dir>/fuzz-work/<target>/.
set -eu

if [ $# -ne 2 ]; then
    echo "usage: $0 <build-dir> <seconds-per-target>" >&2
    exit 2
fi
build=$1
secs=$2
root=$(cd "$(dirname "$0")/.." && pwd)

# Apple's ASan aborts on error by default; make both platforms exit the same way.
ASAN_OPTIONS=${ASAN_OPTIONS:-abort_on_error=0:detect_leaks=0}
UBSAN_OPTIONS=${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}
export ASAN_OPTIONS UBSAN_OPTIONS

found=0
status=0
for exe in "$build"/fuzz/fuzz_*; do
    [ -x "$exe" ] || continue
    found=$((found + 1))
    name=$(basename "$exe")
    work="$build/fuzz-work/$name"
    mkdir -p "$work"
    set -- "$work"
    seeds="$root/fuzz/corpus/${name#fuzz_}"
    if [ -d "$seeds" ]; then
        set -- "$work" "$seeds"
    fi
    log="$build/fuzz-work/$name.log"
    rc=0
    "$exe" -max_total_time="$secs" -seed=1 -rss_limit_mb=1024 -artifact_prefix="$work/" \
        -print_final_stats=1 "$@" >"$log" 2>&1 || rc=$?
    if [ "$name" = fuzz_canary ]; then
        if [ "$rc" -ne 0 ] && grep -q 'AddressSanitizer: heap-buffer-overflow' "$log"; then
            echo "ok   $name: crashed as planted (rc=$rc)"
        else
            echo "FAIL $name: the planted overflow was not reported (rc=$rc); ASan is not active"
            tail -20 "$log"
            status=1
        fi
    elif [ "$rc" -eq 0 ]; then
        runs=$(sed -n 's/^stat::number_of_executed_units: *//p' "$log" | tail -1)
        echo "ok   $name: ${secs}s, ${runs:-?} runs, no crash"
    else
        echo "FAIL $name: rc=$rc"
        tail -40 "$log"
        status=1
    fi
done

if [ "$found" -eq 0 ]; then
    echo "no fuzz targets under $build/fuzz" >&2
    exit 1
fi
exit "$status"
