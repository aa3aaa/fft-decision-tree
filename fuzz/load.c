/* load.c: the load-and-execute fuzz target.
 *
 * Every input is a blob. fcp_load runs on an exact-size copy with an exact-size arena, so ASan
 * sees any read past either. When the blob loads and is small enough to run quickly, fcp_execute
 * runs twice on the same input, with every element no op has written yet (OUT, the work area)
 * filled with one NaN pattern in the first run and another in the second. The outputs must be
 * bit-identical: a read of an element no op wrote would carry the fill into OUT and make them
 * differ (NaN propagates through every arithmetic op the executor has). That is the monitor for
 * the guarantee's "reads only IN, the tables, and already-written elements"; exact-size arrays
 * under ASan are the monitor for "writes only OUT and the work area".
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fcp/fcp.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static double fill(uint64_t payload)
{
    uint64_t bits = UINT64_C(0x7FF8000000000000) | payload;
    double d;
    memcpy(&d, &bits, sizeof d);
    return d;
}

/* Runs the plan with unwritten memory set to `canary`; returns the output (2n doubles). */
static double *run(const fcp_plan *plan, uint64_t n, uint64_t w, double canary)
{
    double *x = malloc(2 * n * sizeof(double));
    double *y = malloc(2 * n * sizeof(double));
    double *work = w != 0 ? malloc(2 * w * sizeof(double)) : NULL;
    if (x == NULL || y == NULL || (w != 0 && work == NULL)) {
        free(x), free(y), free(work);
        return NULL;
    }
    for (uint64_t k = 0; k < 2 * n; ++k) {
        x[k] = 0.25 + (double)(k % 7) - 0.125 * (double)(k % 3);
        y[k] = canary;
    }
    for (uint64_t k = 0; k < 2 * w; ++k)
        work[k] = canary;
    const int in_place = (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
    if (in_place)
        memcpy(y, x, 2 * n * sizeof(double));
    const double *in = in_place ? y : x;
    fcp_status s =
        fcp_execute(plan, n, in, in + n, y, y + n, w, work, work != NULL ? work + w : NULL);
    if (s != FCP_OK)
        abort(); /* a loaded plan with right-sized, disjoint arrays must run */
    free(x);
    free(work);
    return y;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const uint64_t asize = fcp_arena_size(size);
    if (asize == 0)
        return 0;
    uint8_t *blob = malloc(size != 0 ? size : 1);
    void *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
    if (blob == NULL || arena == NULL) {
        free(blob), free(arena);
        return 0;
    }
    if (size != 0)
        memcpy(blob, data, size);
    const fcp_plan *plan = NULL;
    fcp_status s = fcp_load(size, blob, asize, arena, &plan);
    if ((s == FCP_OK) != (plan != NULL))
        abort();
    /* Running is bounded by W(P) <= 2^34 (W1); keep each input well under the 10 s timeout. */
    if (s == FCP_OK && fcp_plan_n(plan) <= 4096 && fcp_plan_work_elems(plan) <= (1u << 16) &&
        fcp_plan_work(plan) <= (UINT64_C(1) << 20)) {
        const uint64_t n = fcp_plan_n(plan);
        const uint64_t w = fcp_plan_work_elems(plan);
        double *a = run(plan, n, w, fill(0xA11CE));
        double *b = run(plan, n, w, fill(0xB0B));
        if (a != NULL && b != NULL && memcmp(a, b, 2 * n * sizeof(double)) != 0)
            abort(); /* OUT depends on memory no op wrote */
        free(a), free(b);
    }
    free(arena);
    free(blob);
    return 0;
}
