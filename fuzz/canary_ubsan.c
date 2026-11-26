/* canary_ubsan.c: the UBSan half of the fuzz build's null control (canary.c is the ASan half).
 *
 * Inputs that start with "U" overflow a signed int. tools/run_fuzzers.sh fails the run unless
 * this target dies with a UBSan "signed integer overflow" report.
 */
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    volatile int x = INT_MAX - 1;
    if (size >= 1 && data[0] == 'U') {
        volatile int y = x + 2; /* the planted bug */
        (void)y;
    }
    return 0;
}
