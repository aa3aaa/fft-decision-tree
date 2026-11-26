/* sanitizer_canary.c: planted bugs, the null control for the sanitizer test builds.
 *
 * ctest runs each mode and passes only if the sanitizer reports it, so an ASan, UBSan or MSan
 * build that has silently lost its instrumentation fails instead of going green.
 * Usage: fcp_sanitizer_canary asan|ubsan|msan
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    /* The planted values depend on argc, so the optimiser cannot fold the bugs away. */
    if (strcmp(argv[1], "asan") == 0) {
        unsigned char *p = calloc(4, 1);
        if (p == NULL)
            return 2;
        volatile unsigned char *v = p;
        v[(size_t)argc + 2u] = 1; /* the planted bug: argc is 2, so index 4 is one past the block */
        free(p);
        return 0;
    }
    if (strcmp(argv[1], "ubsan") == 0) {
        volatile int x = INT_MAX - argc + 1; /* INT_MAX - 1: argc is 2 */
        int y = x + argc;                    /* the planted bug: signed overflow */
        printf("%d\n", y);
        return 0;
    }
    if (strcmp(argv[1], "msan") == 0) {
        int *p = malloc(sizeof *p); /* never written */
        if (p == NULL)
            return 2;
        volatile int *v = p;
        /* MSan reports an uninitialised value only where it decides a branch. The two arms have
         * different side effects, so the optimiser cannot turn the branch into a select (it did,
         * for a plain ?: whose result went to printf, and the canary then passed silently). */
        if (*v > argc)
            puts("above");
        else
            puts("not above");
        free(p);
        return 0;
    }
    return 2;
}
