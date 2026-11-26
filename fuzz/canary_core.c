/* canary_core.c: the core-flags half of the fuzz build's null control.
 *
 * Inputs that start with "S" call the core's planted shift bug (core/san_probe.c). Only code built
 * with the core's own flags can report it, so tools/run_fuzzers.sh's requirement that this target
 * dies with UBSan's "left shift of" report proves FCP_CORE_SAN reached the core.
 */
#include <stddef.h>
#include <stdint.h>

#include "san_probe.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size >= 1 && data[0] == 'S') {
        volatile uint32_t r = fcp_san_probe_shl1(0x80000000u | data[0]);
        (void)r;
    }
    return 0;
}
