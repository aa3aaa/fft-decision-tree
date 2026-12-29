/* codelet_harness.c: CBMC's proof that a codelet stays inside a run with room, for any count and
 * any strides. tools/cbmc_exec.py runs it, and proofs/cbmc/exec_harness.c proves that fcp_execute
 * gives a codelet no other run.
 *
 * Every index in core/codelets/codelets.c has one of three forms: i * S + k * J, i + k * J (its
 * stride is 1) and k * J (its stride is 0), where S and J are the stride and the inner of one slot
 * and k is a constant. The tool writes each as prove_index_y, _x or _a(i, S, k, J), after the slot
 * whose inner it uses, checks that no index is left out, and that undoing it gives back the file.
 *
 *   INDEX    (FCP_CBMC_INDEX) in a run with room, that is with
 *                (count - 1) * S + (radix - 1) * J < length,
 *            the index above is below the length for every i < count and k < radix.
 *   codelet  fcp_codelet_run with constant FCP_CBMC_RADIX, _TW, _INVERSE and _IN_PLACE runs a
 *            codelet that uses each index as INDEX allows, and every access is inside its array.
 *            The tool takes out the bodies of all the codelets but the one that should run, so the
 *            dispatcher cannot reach another unseen. */
#include <stddef.h>
#include <stdint.h>

#include "codelets/codelets.h"
#include "plan.h"

#ifdef FCP_CBMC_REACH
#define REACHED(text) __CPROVER_assert(0, "reach: " text)
/* As in exec_harness.c: each assertion fails wherever it is reached. */
#define __CPROVER_assert(condition, text) __CPROVER_assert((condition) && 0, text)
#else
#define REACHED(text) ((void)0)
#endif

uint32_t nondet_u32(void);
void *__CPROVER_allocate(__CPROVER_size_t size, __CPROVER_bool zero);

static uint64_t any_field(void)
{
    const uint32_t x = nondet_u32();
    __CPROVER_assume(x <= FCP_MAX_FIELD);
    return x;
}

#ifdef FCP_CBMC_INDEX
/* a * b for a <= most, where the product most * b is top: exec_harness.c's PRODUCT. */
static uint64_t product_below(uint64_t a, uint64_t b, uint64_t most, uint64_t top)
{
    __CPROVER_assert(a <= most && most <= FCP_MAX_FIELD && b <= FCP_MAX_FIELD, "PRODUCT's range");
    const uint64_t p = ((uint64_t)nondet_u32() << 32) | nondet_u32();
    __CPROVER_assume(p <= top);
    return p;
}

void harness(void)
{
    const uint64_t count = any_field();
    const uint64_t stride = any_field();
    const uint64_t inner = any_field();
    const uint64_t radix = nondet_u32();
    const uint64_t len = nondet_u32();
    const uint64_t batch_top = ((uint64_t)nondet_u32() << 32) | nondet_u32();
    const uint64_t inner_top = ((uint64_t)nondet_u32() << 32) | nondet_u32();
    __CPROVER_assume(count >= 1u && radix >= 1u && radix <= 16u);
    __CPROVER_assume(batch_top <= UINT64_C(1) << 56 && inner_top <= UINT64_C(1) << 56);
    __CPROVER_assume(batch_top + inner_top < len); /* the run has room */
    const uint64_t i = nondet_u32();
    const uint64_t k = nondet_u32();
    __CPROVER_assume(i < count && k < radix);
    const uint64_t at = product_below(i, stride, count - 1u, batch_top) +
                        product_below(k, inner, radix - 1u, inner_top);
    __CPROVER_assert(at < len, "an index of a run with room is below the length");
    REACHED("an index");
}
#else

static fcp_dft_run run;

/* INDEX: an index of the slot, which fits 32 bits because the length does. */
#define PROVE_INDEX(V)                                                                             \
    uint64_t prove_index_##V(uint64_t i, uint64_t stride, uint64_t k, uint64_t inner)              \
    {                                                                                              \
        __CPROVER_assert(i < run.count && k < FCP_CBMC_RADIX && stride == run.V##s &&              \
                             inner == run.V##j,                                                    \
                         "an index of the run's own invocations and strides");                     \
        const uint64_t at = nondet_u32();                                                          \
        __CPROVER_assume(at < run.V##len);                                                         \
        return at;                                                                                 \
    }
PROVE_INDEX(y)
PROVE_INDEX(x)
PROVE_INDEX(a)

/* The tool writes each loop as one iteration, of this number. What the iterations before wrote, in
 * DST's arrays, is any value. */
uint64_t prove_any(double *re, double *im)
{
    __CPROVER_havoc_object(re);
    __CPROVER_havoc_object(im);
    return ((uint64_t)nondet_u32() << 32) | nondet_u32();
}

/* The value is any: no address rests on one. */
double __builtin_fma(double a, double b, double c)
{
    double any;
    return any;
}

static double *doubles(uint64_t n)
{
    return (double *)__CPROVER_allocate(n * sizeof(double), 0);
}

void harness(void)
{
    run.count = any_field();
    run.ys = any_field();
    run.yj = any_field();
    run.xs = any_field();
    run.xj = any_field();
    run.as = any_field();
    run.aj = any_field();
    run.ylen = nondet_u32();
    run.xlen = nondet_u32();
    run.alen = nondet_u32();
    __CPROVER_assume(run.count >= 1u);
    run.yr = doubles(run.ylen);
    run.yi = doubles(run.ylen);
    /* A codelet has no business with SRC in place, where the executor gives it DST's arrays, nor
     * with twiddles that it does not use, where it gives NULL. Here that SRC has no element, so a
     * read of it would be reported. */
    run.xr = doubles(FCP_CBMC_IN_PLACE ? 0u : run.xlen);
    run.xi = doubles(FCP_CBMC_IN_PLACE ? 0u : run.xlen);
    run.ar = FCP_CBMC_TW == FCP_TW_NONE ? NULL : doubles(run.alen);
    run.ai = FCP_CBMC_TW == FCP_TW_NONE ? NULL : doubles(run.alen);
    const fcp_dft_run given = run;
    /* Any byte of an array that it reads. */
    const uint32_t w = FCP_CBMC_IN_PLACE ? 2u + nondet_u32() % 2u : nondet_u32() % 4u;
    const uint8_t *array =
        (const uint8_t *)(w == 0u ? run.xr : (w == 1u ? run.xi : (w == 2u ? run.ar : run.ai)));
    const uint64_t at = ((uint64_t)nondet_u32() << 32) | nondet_u32();
    __CPROVER_assume(array == NULL || at < 8u * (w < 2u ? run.xlen : run.alen));
    const uint8_t was = array == NULL ? 0u : array[at];
    const int ran =
        fcp_codelet_run(FCP_CBMC_RADIX, FCP_CBMC_TW, FCP_CBMC_INVERSE, FCP_CBMC_IN_PLACE, &given);
    __CPROVER_assert(ran == 1, "there is a codelet for the run");
    __CPROVER_assert(given.count == run.count && given.ys == run.ys && given.yj == run.yj &&
                         given.xs == run.xs && given.xj == run.xj && given.as == run.as &&
                         given.aj == run.aj && given.ylen == run.ylen && given.xlen == run.xlen &&
                         given.alen == run.alen && given.yr == run.yr && given.yi == run.yi &&
                         given.xr == run.xr && given.xi == run.xi && given.ar == run.ar &&
                         given.ai == run.ai,
                     "a codelet does not change its run");
    __CPROVER_assert(array == NULL || array[at] == was,
                     "a codelet writes nothing to what it reads");
    REACHED("the codelet has run");
}
#endif
