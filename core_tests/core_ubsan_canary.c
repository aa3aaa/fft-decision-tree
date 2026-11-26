/* core_ubsan_canary.c: calls one of the core's planted bugs (core/san_probe.c), chosen by argv[1].
 * ctest runs each mode and requires its own UBSan report; see core_tests/CMakeLists.txt. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "san_probe.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s add|inc|narrow|shl1\n", argv[0]);
        return 2;
    }
    /* The operands come from argc (2), so the compiler cannot fold the calls away. */
    const uint32_t one = (uint32_t)argc - 1u;
    if (strcmp(argv[1], "add") == 0)
        printf("%d\n", (int)fcp_san_probe_add(INT32_MAX, (int32_t)one));
    else if (strcmp(argv[1], "inc") == 0)
        printf("%u\n", (unsigned)fcp_san_probe_inc(UINT32_MAX - 1u + one));
    else if (strcmp(argv[1], "narrow") == 0)
        printf("%u\n", (unsigned)fcp_san_probe_narrow(255u + one));
    else if (strcmp(argv[1], "shl1") == 0)
        printf("%u\n", (unsigned)fcp_san_probe_shl1(0x7fffffffu + one));
    else
        return 2;
    return 0;
}
