/* bounds_canary.c: the null control for the -fbounds-safety build.
 *
 * It reads one element past a pointer annotated with FCP_COUNTED_BY. Built with -fbounds-safety
 * that read traps (SIGTRAP, exit status 133 from the shell); without it the read silently goes
 * out of bounds. It is compiled with the core's own options, so ctest passing only on the trap
 * shows that the annotations in include/fcp are live and that the core target got -fbounds-safety.
 */
#include <stddef.h>

#include "fcp/annot.h"

static int read_at(const int *FCP_COUNTED_BY(n) p, size_t n, size_t i)
{
    return p[i];
}

int main(int argc, char **argv)
{
    (void)argv;
    int a[4] = {1, 2, 3, 4};
    return read_at(a, 4, (size_t)argc + 3u); /* argc is 1, so this reads a[4] */
}
