/* load.c: the load-and-execute fuzz target, also built as a plain replay program (replay.c).
 *
 * Every input is a blob. It is loaded from memory that ends at 16 KiB of guard pages, into an arena
 * that does too. When the blob loads and is small enough to run quickly, fcp_execute runs twice on
 * the same input. In the first run each of its arrays ends at the guard pages, and in the second
 * each starts right behind them, so an access up to 16 KiB outside an array faults in one of the
 * two, in any build. Every element that no op has written yet (OUT, the work area) holds one NaN
 * pattern in the first run and another in the second. The outputs must be bit-identical: a read of
 * an element no op wrote would carry the pattern into OUT and make them differ (NaN propagates
 * through every arithmetic op the executor has).
 *
 * With ASan the rest of each array's memory is poisoned, so an access further out is reported too.
 * With MSan the unwritten elements are uninitialised, and so is OUT where it depends on one.
 *
 * Limits of this target, not of the format: 2^14 elements in n and in the work area, 64 ops and
 * 2^20 element-steps in a plan that is run. The plans at the format's own limits are golden blobs,
 * which are loaded and not run.
 *
 * At exit the target prints how many inputs got each rule's status, how many plans ran and the CPU
 * time (tools/run_fuzzers.sh and tools/fuzz_campaign.py read them).
 */
#define _DEFAULT_SOURCE /* glibc's MAP_ANON, with -std=c17 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "fcp/fcp.h"
#include "target.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/asan_interface.h>
#define POISON(p, bytes) ASAN_POISON_MEMORY_REGION(p, bytes)
#define UNPOISON(p, bytes) ASAN_UNPOISON_MEMORY_REGION(p, bytes)
#endif
#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>
#define UNINITIALISED(p, bytes) __msan_allocated_memory(p, bytes)
#endif
#endif
#ifndef POISON
#define POISON(p, bytes) ((void)(p), (void)(bytes))
#define UNPOISON(p, bytes) ((void)(p), (void)(bytes))
#endif
#ifndef UNINITIALISED
#define UNINITIALISED(p, bytes) ((void)(p), (void)(bytes))
#endif

enum { MAX_ELEMS = 1 << 14, MAX_BLOB = 1 << 16, MAX_RUN_OPS = 64 };
#define MAX_RUN_WORK (UINT64_C(1) << 20)

/* ---- Memory between two guard pages ------------------------------------------------------- */

typedef struct region {
    uint8_t *start; /* `size` bytes, with GUARD bytes before and behind that cannot be touched */
    size_t size;
} region;

enum { GUARD = 1 << 14 }; /* 16 KiB, a page on the M4, four on most Linux machines */

/* Makes the region on its first use. `most` is the most that is ever asked of it. */
static uint8_t *place(region *r, size_t most, size_t bytes, int at_end)
{
    if (r->start == NULL) {
        const size_t page = (size_t)sysconf(_SC_PAGESIZE);
        const size_t guard = (GUARD + page - 1) / page * page;
        r->size = (most + page - 1) / page * page;
        uint8_t *m =
            mmap(NULL, r->size + 2 * guard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (m == MAP_FAILED || mprotect(m, guard, PROT_NONE) != 0 ||
            mprotect(m + guard + r->size, guard, PROT_NONE) != 0) {
            perror("a region between guard pages");
            exit(1);
        }
        r->start = m + guard;
    }
    UNPOISON(r->start, r->size);
    uint8_t *p = at_end ? r->start + (r->size - bytes) : r->start;
    if (at_end)
        POISON(r->start, r->size - bytes);
    else
        POISON(p + bytes, r->size - bytes);
    return p;
}

/* ---- The runs ----------------------------------------------------------------------------- */

static uint64_t count[FCP_E_F1_OUT + 1];
static uint64_t inputs;
uint64_t fcp_plans_run;
const char *fcp_replay_path;

_Noreturn static void fail(const char *what, fcp_status s)
{
    fprintf(stderr, "%s: %s (%s)\n", fcp_replay_path != NULL ? fcp_replay_path : "fuzz_load", what,
            fcp_status_name(s));
    abort();
}

static void print_counts(void)
{
    for (fcp_status s = 0; s <= FCP_E_F1_OUT; ++s)
        if (s == FCP_OK || s >= FCP_E_H1_HEADER)
            fprintf(stderr, "status::%s: %llu\n", fcp_status_name(s), (unsigned long long)count[s]);
    fprintf(stderr, "status::inputs: %llu\nstatus::plans_run: %llu\nstatus::cpu_seconds: %llu\n",
            (unsigned long long)inputs, (unsigned long long)fcp_plans_run,
            (unsigned long long)(clock() / CLOCKS_PER_SEC));
}

static double nan_with(uint64_t payload)
{
    const uint64_t bits = UINT64_C(0x7FF8000000000000) | payload;
    double d;
    memcpy(&d, &bits, sizeof d);
    return d;
}

/* Runs the plan with unwritten memory set to `fill`, and copies the output to `out`. */
static void run(const fcp_plan *plan, size_t n, size_t w, double fill, int at_end, double *out)
{
    static region regions[6];
    const int in_place = (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
    double *a[6]; /* x_re, x_im, y_re, y_im, work_re, work_im */
    for (int i = in_place ? 2 : 0; i < 6; ++i) {
        const size_t bytes = (i < 4 ? n : w) * sizeof(double);
        a[i] = (double *)(void *)place(&regions[i], MAX_ELEMS * sizeof(double), bytes, at_end);
        const int input = i < 2 || (in_place && i < 4);
        for (size_t k = 0; k < bytes / sizeof(double); ++k)
            a[i][k] = input
                          ? 0.25 + (double)((k + (size_t)(i & 1) * 5) % 7) - 0.125 * (double)(k % 3)
                          : fill;
        if (!input)
            UNINITIALISED(a[i], bytes);
    }
    if (in_place) {
        a[0] = a[2];
        a[1] = a[3];
    }
    const fcp_status s =
        fcp_execute(plan, n, a[0], a[1], a[2], a[3], w, w != 0 ? a[4] : NULL, w != 0 ? a[5] : NULL);
    if (s != FCP_OK)
        fail("fcp_execute does not run a plan that was loaded", s);
    memcpy(out, a[2], n * sizeof(double));
    memcpy(out + n, a[3], n * sizeof(double));
}

/* The number of ops, from the blob's header. The plan is loaded, so the header is right. */
static unsigned ops_of(const uint8_t *blob)
{
    return blob[30] | (unsigned)blob[31] << 8;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static region blob_region, arena_region;
    static double first[2 * MAX_ELEMS], second[2 * MAX_ELEMS];
    if (inputs++ == 0)
        atexit(print_counts);
    if (size > MAX_BLOB)
        return 0;
    const uint64_t asize = fcp_arena_size(size);
    uint8_t *blob = place(&blob_region, MAX_BLOB, size, 1);
    if (size != 0)
        memcpy(blob, data, size);
    /* The arena's size is a multiple of its alignment, so one that ends at a page is aligned. */
    uint8_t *arena = place(&arena_region, (size_t)fcp_arena_size(MAX_BLOB), (size_t)asize, 1);
    UNINITIALISED(arena, (size_t)asize);
    const fcp_plan *plan = NULL;
    const fcp_status s = fcp_load(size, blob, asize, arena, &plan);
    if ((s == FCP_OK) != (plan != NULL))
        fail("fcp_load sets the plan exactly when it returns FCP_OK", s);
    if (s != FCP_OK && (s < FCP_E_H1_HEADER || s > FCP_E_F1_OUT))
        fail("fcp_load returns the status of a rule", s); /* not FCP_E_INTERNAL, for one */
    ++count[s];
    if (s != FCP_OK || fcp_plan_n(plan) > MAX_ELEMS || fcp_plan_work_elems(plan) > MAX_ELEMS ||
        fcp_plan_work(plan) > MAX_RUN_WORK || ops_of(blob) > MAX_RUN_OPS)
        return 0;
    ++fcp_plans_run;
    const size_t n = (size_t)fcp_plan_n(plan), w = (size_t)fcp_plan_work_elems(plan);
    run(plan, n, w, nan_with(0xA11CE), 1, first);
    run(plan, n, w, nan_with(0xB0B), 0, second);
    if (memcmp(first, second, 2 * n * sizeof(double)) != 0)
        fail("OUT depends on an element that no op wrote", s);
    return 0;
}
