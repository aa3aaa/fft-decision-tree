/* canary_core.c: the core-flags half of the fuzz build's null control.
 *
 * Built four times, once per FCP_PROBE (1 to 4), as fuzz_canary_core_<probe>. Every input calls
 * one of the core's planted bugs (core/san_probe.c). Only code built with the core's own flags
 * can report it, so tools/run_fuzzers.sh's requirement that each target dies with its own UBSan
 * report proves each UBSan group reached the core.
 */
#include <stddef.h>
#include <stdint.h>

#include "san_probe.h"

#ifndef FCP_PROBE
#error "build with -DFCP_PROBE=1..4"
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const uint32_t b = size > 0 ? data[0] : 0u;
#if FCP_PROBE == 1
    volatile int32_t r = fcp_san_probe_add(INT32_MAX, 1 + (int32_t)(b & 1u));
#elif FCP_PROBE == 2
    volatile uint32_t r = fcp_san_probe_inc(UINT32_MAX - (b & 1u) * 0u);
#elif FCP_PROBE == 3
    volatile uint8_t r = fcp_san_probe_narrow(256u + b);
#else
    volatile uint32_t r = fcp_san_probe_shl1(0x80000000u | b);
#endif
    (void)r;
    return 0;
}
