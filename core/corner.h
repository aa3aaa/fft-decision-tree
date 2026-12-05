/* corner.h: O3's arithmetic, the max corner of a slot (docs/format.md section 6), written once for
 * any unsigned type.
 *
 * FCP_DEFINE_CORNER(NAME, T) defines a function NAME(off, count, stride, bad). It returns
 *     off + sum_k (count[k] - 1) * stride[k]      over the FCP_CORNER_TERMS terms,
 * or sets *bad and returns 0 when that does not fit T. Every count is at least 1 (O1). load.c
 * defines it for uint64_t, and core_tests/test_corner.c for types narrow enough to try every input.
 * The lemmas about the number it returns are in proofs/z3/.
 */
#ifndef FCP_CORE_CORNER_H
#define FCP_CORE_CORNER_H

#include <stdint.h>

#include "plan.h"

/* The loops, and the r elements of one invocation (count e, stride inner). */
#define FCP_CORNER_TERMS (FCP_MAX_DIMS + 1u)

#define FCP_DEFINE_CORNER(NAME, T)                                                                 \
    static T NAME(T off, const T count[FCP_CORNER_TERMS], const T stride[FCP_CORNER_TERMS],        \
                  uint32_t *bad)                                                                   \
    {                                                                                              \
        T hi = off;                                                                                \
        for (uint32_t k = 0; k < FCP_CORNER_TERMS; ++k) {                                          \
            T term = 0;                                                                            \
            if (__builtin_mul_overflow((T)(count[k] - 1u), stride[k], &term) ||                    \
                __builtin_add_overflow(hi, term, &hi)) {                                           \
                *bad = 1;                                                                          \
                return 0;                                                                          \
            }                                                                                      \
        }                                                                                          \
        return hi;                                                                                 \
    }

#endif /* FCP_CORE_CORNER_H */
