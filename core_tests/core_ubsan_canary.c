/* core_ubsan_canary.c: calls the core's planted shift bug (core/san_probe.c).
 *
 * ctest passes only if UBSan reports it. The report can come only from code compiled with the
 * core's own flags, so this proves FCP_CORE_SAN reached the core target.
 */
#include <stdint.h>
#include <stdio.h>

#include "san_probe.h"

int main(int argc, char **argv)
{
    (void)argv;
    /* argc is 1, so this is 2^31: shifting it left by one loses the top bit. */
    uint32_t r = fcp_san_probe_shl1(0x80000000u + (uint32_t)argc - 1u);
    printf("%u\n", r);
    return 0;
}
