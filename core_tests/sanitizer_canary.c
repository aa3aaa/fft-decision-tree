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
        v[(size_t)argc + 2u] = 1; /* one past the 4-byte block */
        free(p);
        return 0;
    }
    if (strcmp(argv[1], "ubsan") == 0) {
        volatile int x = INT_MAX - 1 + argc;
        int y = x + argc; /* signed overflow */
        printf("%d\n", y);
        return 0;
    }
    if (strcmp(argv[1], "msan") == 0) {
        int *p = malloc(sizeof *p); /* never written */
        if (p == NULL)
            return 2;
        int r = *p > 0 ? 1 : 0; /* branch on an uninitialised value */
        free(p);
        printf("%d\n", r);
        return 0;
    }
    return 2;
}
