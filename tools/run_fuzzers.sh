#!/bin/sh
# Run every fuzz target in a build for a fixed time, after checking the null controls.
#
# Usage: tools/run_fuzzers.sh <build-dir> <seconds-per-target>
#
# Null controls, all required:
#   - fuzz_canary must die with an ASan heap-buffer-overflow report;
#   - fuzz_canary_ubsan must die with a UBSan signed-integer-overflow report;
#   - each fuzz_canary_core_<probe> must die with its own UBSan report from the core's planted
#     bugs (core/san_probe.c), which proves each UBSan group reached the core;
#   - every member of the core archive must reference __asan_init, and every member with code the
#     libFuzzer coverage hook, because the other canaries are separate translation units. The
#     archive must also hold a hook on a comparison (trace-cmp), which tells libFuzzer the values
#     compared.
# Every other target must run clean, and fuzz_load must have got somewhere: its log has to show that
# fcp_load returned the status of every rule but W1, and that at least one input in a hundred was a
# plan that ran. Its seeds are valid plans, so each rejection is one that the fuzzer found. W1 needs a
# plan far above the target's limits; golden blobs have it.
#
# Each input gets at most 10 s (-timeout), so a hang fails in seconds rather than after libFuzzer's
# default 20 minutes. Crash inputs and logs are written to <build-dir>/fuzz-work/.
set -eu

if [ $# -ne 2 ]; then
    echo "usage: $0 <build-dir> <seconds-per-target>" >&2
    exit 2
fi
build=$1
secs=$2
case $secs in
'' | *[!0-9]* | 0*)
    echo "$0: seconds must be a positive integer" >&2
    exit 2
    ;;
esac
root=$(cd "$(dirname "$0")/.." && pwd)

# docs/plan.md §4: the fuzz launcher respects the bench lock. Start again under tools/bench_lock.py,
# which takes ~/.fcp-bench.lock as the harness's preflight does, and refuses (exit 75) while a timing
# run holds it. The fuzzers then inherit the lock.
if [ "${FCP_BENCH_LOCK_HELD:-}" != 1 ]; then
    exec python3 -I "$root/tools/bench_lock.py" -- "$0" "$@"
fi

# Apple's ASan aborts on error by default; make both platforms exit the same way.
ASAN_OPTIONS=${ASAN_OPTIONS:-abort_on_error=0:detect_leaks=0}
UBSAN_OPTIONS=${UBSAN_OPTIONS:-abort_on_error=0:print_stacktrace=1:halt_on_error=1}
export ASAN_OPTIONS UBSAN_OPTIONS

status=0
"$root/tools/check_instrumented.sh" "$build/core/libfcp_core.a" __asan_init \
    code:__sanitizer_cov_8bit_counters_init || status=1
if ! nm -u "$build/core/libfcp_core.a" 2>/dev/null | grep -q -E '__sanitizer_cov_trace_(const_)?cmp[1248]$'; then
    echo "FAIL $build/core/libfcp_core.a has no hook on a comparison: it was built without trace-cmp"
    status=1
fi

for c in fuzz_canary fuzz_canary_ubsan fuzz_canary_core_add fuzz_canary_core_inc \
    fuzz_canary_core_narrow fuzz_canary_core_shl1; do
    if [ ! -x "$build/fuzz/$c" ]; then
        echo "FAIL $c not found under $build/fuzz: without the null control a clean run means nothing"
        status=1
    fi
done

found=0
for exe in "$build"/fuzz/fuzz_*; do
    [ -x "$exe" ] || continue
    found=$((found + 1))
    name=$(basename "$exe")
    work="$build/fuzz-work/$name"
    mkdir -p "$work"
    seeds="$root/fuzz/corpus/${name#fuzz_}"
    log="$build/fuzz-work/$name.log"
    rc=0
    if [ -d "$seeds" ]; then
        "$exe" -max_total_time="$secs" -timeout=10 -seed=1 -rss_limit_mb=1024 -max_len=16384 \
            -artifact_prefix="$work/" -print_final_stats=1 "$work" "$seeds" >"$log" 2>&1 || rc=$?
    else
        "$exe" -max_total_time="$secs" -timeout=10 -seed=1 -rss_limit_mb=1024 \
            -artifact_prefix="$work/" -print_final_stats=1 "$work" >"$log" 2>&1 || rc=$?
    fi
    case $name in
    fuzz_canary) want='AddressSanitizer: heap-buffer-overflow' ;;
    fuzz_canary_ubsan) want='runtime error: signed integer overflow' ;;
    fuzz_canary_core_add) want='runtime error: signed integer overflow' ;;
    fuzz_canary_core_inc) want='runtime error: unsigned integer overflow' ;;
    fuzz_canary_core_narrow) want='runtime error: implicit conversion from type' ;;
    fuzz_canary_core_shl1) want='runtime error: left shift of' ;;
    fuzz_canary*) want='(no pattern: every canary needs one)' ;;
    *) want= ;;
    esac
    if [ -n "$want" ]; then
        if [ "$rc" -ne 0 ] && grep -q "$want" "$log"; then
            echo "ok   $name: crashed as planted (rc=$rc)"
        else
            echo "FAIL $name: the planted bug was not reported (rc=$rc); the sanitizer is not active"
            tail -20 "$log"
            status=1
        fi
    elif [ "$rc" -eq 0 ]; then
        runs=$(sed -n 's/^stat::number_of_executed_units: *//p' "$log" | tail -1)
        if [ "$name" != fuzz_load ]; then
            echo "ok   $name: ${secs}s, ${runs:-?} runs, no crash"
            continue
        fi
        inputs=$(sed -n 's/^status::inputs: *//p' "$log")
        plans=$(sed -n 's/^status::plans_run: *//p' "$log")
        never=$(sed -n 's/^status::\(FCP_[A-Z0-9_]*\): 0$/\1/p' "$log" | grep -v '^FCP_E_W1_WORK$' | tr '\n' ' ')
        if [ -n "$never" ] || [ "$((${plans:-0} * 100))" -lt "${inputs:-1}" ]; then
            echo "FAIL $name: ${plans:-no} plans ran of ${inputs:-?} inputs; never returned: ${never:-(none)}"
            status=1
        else
            echo "ok   $name: ${secs}s, ${runs:-?} runs, no crash, ${plans} plans run, every rule but W1 broken"
        fi
    else
        echo "FAIL $name: rc=$rc"
        tail -40 "$log"
        status=1
    fi
done

if [ "$found" -eq 0 ]; then
    echo "FAIL no fuzz targets under $build/fuzz"
    status=1
fi
exit "$status"
