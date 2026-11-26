/* driver.c: runs the core's C test cases.
 *
 * Usage: fcp_core_tests [--list | case-name ...]
 * With no arguments every case runs. Output is TAP; the exit status is 0 only if every case
 * that ran passed.
 */
#include <stdio.h>
#include <string.h>

#include "check.h"

typedef struct fcpt_case {
    const char *name;
    fcpt_fn fn;
} fcpt_case;

#define FCPT_ENTRY(name) {#name, fcpt_case_##name},
static const fcpt_case cases[] = {FCPT_CASES(FCPT_ENTRY)};
#undef FCPT_ENTRY

enum { n_cases = (int)(sizeof cases / sizeof cases[0]) };

static int selected(const char *name, int argc, char **argv)
{
    if (argc <= 1)
        return 1;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], name) == 0)
            return 1;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--list") == 0) {
        for (int i = 0; i < n_cases; ++i)
            printf("%s\n", cases[i].name);
        return 0;
    }

    /* A misspelt case name must fail, not silently run fewer cases. */
    for (int a = 1; a < argc; ++a) {
        int known = 0;
        for (int i = 0; i < n_cases; ++i)
            known |= strcmp(argv[a], cases[i].name) == 0;
        if (!known) {
            fprintf(stderr, "no test case named %s\n", argv[a]);
            return 1;
        }
    }

    int ran = 0;
    int failed = 0;
    for (int i = 0; i < n_cases; ++i) {
        if (!selected(cases[i].name, argc, argv))
            continue;
        fcpt_ctx t = {cases[i].name, 0};
        cases[i].fn(&t);
        ++ran;
        if (t.failures != 0)
            ++failed;
        printf("%s %d - %s\n", t.failures == 0 ? "ok" : "not ok", ran, cases[i].name);
    }
    printf("1..%d\n", ran);
    if (ran == 0) {
        fprintf(stderr, "no test case matched\n");
        return 1;
    }
    return failed == 0 ? 0 : 1;
}
