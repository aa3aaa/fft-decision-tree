/* check.h: a minimal test harness for the core, in plain C17.
 *
 * GoogleTest cannot run under MemorySanitizer without an instrumented libc++, and the
 * -fbounds-safety build has no libFuzzer, so the core gets its own driver with no C++ in it.
 */
#ifndef FCP_CHECK_H
#define FCP_CHECK_H

#include <stdio.h>

typedef struct fcpt_ctx {
    const char *test;
    int failures;
} fcpt_ctx;

typedef void (*fcpt_fn)(fcpt_ctx *t);

#define FCPT_CHECK(t, cond)                                                                        \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: %s: CHECK(%s) failed\n", __FILE__, __LINE__, (t)->test,        \
                    #cond);                                                                        \
            ++(t)->failures;                                                                       \
        }                                                                                          \
    } while (0)

/* Every test case, in run order. Add a case here and define it with FCPT_CASE in any test file. */
#define FCPT_CASES(X)                                                                              \
    X(abi_version_matches_header)                                                                  \
    X(every_status_has_its_own_name)                                                               \
    X(unknown_status_has_a_name)                                                                   \
    X(codes_no_blob_gives_are_the_ones_written_here)                                               \
    X(corner_8_bits)                                                                               \
    X(corner_12_bits)                                                                              \
    X(corner_five_terms)                                                                           \
    X(load_argument_checks)                                                                        \
    X(load_arena_size)                                                                             \
    X(execute_argument_checks)                                                                     \
    X(execute_array_checks)                                                                        \
    X(load_geometry_matches_the_addresses)                                                         \
    X(load_w1_charges_generic_r_squared)                                                           \
    X(load_work_counts_generic_r_squared)                                                          \
    X(load_corpus_matches_model)                                                                   \
    X(golden_blobs)                                                                                \
    X(golden_op_limit)

#define FCPT_CASE(name) void fcpt_case_##name(fcpt_ctx *t)
#define FCPT_DECLARE(name) FCPT_CASE(name);
FCPT_CASES(FCPT_DECLARE)
#undef FCPT_DECLARE

#endif /* FCP_CHECK_H */
