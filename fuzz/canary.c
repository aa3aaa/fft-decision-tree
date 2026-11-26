/* canary.c: a deliberately broken target, the fuzz build's null control.
 *
 * Inputs that start with "FCP" write one byte past a 4-byte heap block. Without ASan that write
 * lands in malloc's slack and nothing crashes, so this target crashes only if ASan is really
 * active. tools/run_fuzzers.sh fails the run unless it reports a heap-buffer-overflow.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    unsigned char *p = calloc(4, 1);
    if (p == NULL)
        return 0;
    size_t end = 3;
    if (size >= 3 && data[0] == 'F' && data[1] == 'C' && data[2] == 'P')
        end = 4; /* the planted bug */
    /* volatile, so the optimiser cannot drop a store into memory that is freed next */
    volatile unsigned char *v = p;
    v[end] = 1;
    free(p);
    return 0;
}
