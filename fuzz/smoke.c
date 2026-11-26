/* smoke.c: an M0 toolchain check, not a real fuzz target.
 *
 * It proves that libFuzzer, ASan and UBSan build, link and run against the core on each CI
 * toolchain. The load-and-execute target with its shadow-bitmap monitor replaces it in M1.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fcp/fcp.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    int32_t v = 0;
    if (size >= sizeof v)
        memcpy(&v, data, sizeof v);
    const char *name = fcp_status_name((fcp_status)v);
    if (name == NULL || strncmp(name, "FCP_", 4) != 0)
        __builtin_trap();
    return 0;
}
