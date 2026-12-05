/* test_load.c: fcp_load and fcp_execute.
 *
 * load_corpus_matches_model is the differential test against tools/fmt_model.py: for every blob
 * of the corpus that tools/load_corpus.py writes (a CTest fixture), fcp_load must name the same
 * first failing rule as the model, and on OK fcp_plan_work must equal the model's W(P) and
 * fcp_execute must reproduce the model's output.
 * Blobs, arenas and buffers are allocated at their exact sizes, so the sanitizer and
 * -fbounds-safety builds catch any access past them, and the work and output arrays start as
 * NaN, so a read of an element no op wrote shows up in the result. The hand-built plans check
 * W(P) against sums worked out by hand. The other cases cover the argument checks, which no blob
 * can reach.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fcp/fcp.h"
#include "plan.h"

#ifndef FCP_CORPUS_DIR_DEFAULT
#define FCP_CORPUS_DIR_DEFAULT "load-corpus"
#endif

/* An OK corpus blob is executed only up to this W(P), as in tools/load_corpus.py
   (EXECUTE_MAX_WORK); the case fails if any OK blob is above it. */
#define CORPUS_MAX_EXEC_WORK (UINT64_C(1) << 20)

static const char *corpus_dir(void)
{
    const char *d = getenv("FCP_CORPUS_DIR");
    return d != NULL ? d : FCP_CORPUS_DIR_DEFAULT;
}

/* The file's bytes in a malloc'd block of exactly its size (at least 1). */
static uint8_t *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    size_t cap = 4096;
    size_t used = 0;
    uint8_t *buf = malloc(cap);
    size_t got;
    while (buf != NULL && (got = fread(buf + used, 1, cap - used, f)) > 0) {
        used += got;
        if (used == cap) {
            cap *= 2;
            uint8_t *bigger = realloc(buf, cap);
            if (bigger == NULL) {
                free(buf);
                buf = NULL;
            }
            buf = bigger;
        }
    }
    fclose(f);
    if (buf == NULL)
        return NULL;
    uint8_t *exact = malloc(used != 0 ? used : 1);
    if (exact != NULL && used != 0)
        memcpy(exact, buf, used);
    free(buf);
    *len = used;
    return exact;
}

/* "FCP_E_H1_HEADER" -> "H1", "FCP_OK" -> "OK", written into out. */
static void rule_of(fcp_status s, char out[16])
{
    const char *name = fcp_status_name(s);
    if (strcmp(name, "FCP_OK") == 0) {
        strcpy(out, "OK");
        return;
    }
    const char *p = strncmp(name, "FCP_E_", 6) == 0 ? name + 6 : name;
    size_t k = 0;
    while (p[k] != '\0' && p[k] != '_' && k < 15) {
        out[k] = p[k];
        ++k;
    }
    out[k] = '\0';
}

static double *nan_array(uint64_t n)
{
    double *a = malloc(n != 0 ? n * sizeof(double) : sizeof(double));
    for (uint64_t k = 0; a != NULL && k < n; ++k)
        a[k] = NAN;
    return a;
}

/* Mutated tables can hold values near the overflow threshold, where C (with fused multiply-adds)
 * and Python round differently into infinity: such outputs are not compared. */
static int comparable(const double *yr, const double *yi, uint64_t n)
{
    for (uint64_t k = 0; k < n; ++k)
        if (!(fabs(yr[k]) < 1e280) || !(fabs(yi[k]) < 1e280))
            return 0;
    return 1;
}

/* max_k |got_k - want_k| over the larger of max_k |want_k| and max_k |x_k|; infinity if got has a
 * NaN. The input counts because some random plans cancel to zero everywhere: their outputs are only
 * rounding errors of terms of the input's size, and those differ between C and Python. */
static double rel_err(const double *gr, const double *gi, const double *wr, const double *wi,
                      const double *xr, const double *xi, uint64_t n)
{
    double num = 0;
    double den = 0;
    for (uint64_t k = 0; k < n; ++k) {
        if (isnan(gr[k]) || isnan(gi[k]))
            return INFINITY;
        num = fmax(num, fmax(fabs(gr[k] - wr[k]), fabs(gi[k] - wi[k])));
        den = fmax(den, fmax(fabs(wr[k]), fabs(wi[k])));
        den = fmax(den, fmax(fabs(xr[k]), fabs(xi[k])));
    }
    return den > 0 ? num / den : num;
}

/* Executes a loaded plan on the corpus input and compares with the model's output. */
static void run_and_compare(fcpt_ctx *t, const fcp_plan *plan, const char *dir, const char *name,
                            uint64_t n, int *compared, int *overflowing)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.io", dir, name);
    FILE *io = fopen(path, "r");
    FCPT_CHECK(t, io != NULL);
    if (io == NULL)
        return;
    double *xr = nan_array(n), *xi = nan_array(n), *yr = nan_array(n), *yi = nan_array(n);
    double *outr = nan_array(n), *outi = nan_array(n);
    int ok = xr && xi && yr && yi && outr && outi;
    for (uint64_t k = 0; ok && k < n; ++k)
        ok = fscanf(io, "%lf %lf %lf %lf", &xr[k], &xi[k], &yr[k], &yi[k]) == 4;
    fclose(io);
    FCPT_CHECK(t, ok);
    const uint64_t w = fcp_plan_work_elems(plan);
    double *wr = w != 0 ? nan_array(w) : NULL;
    double *wi = w != 0 ? nan_array(w) : NULL;
    const int in_place = (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
    if (ok && in_place) {
        memcpy(outr, xr, n * sizeof(double));
        memcpy(outi, xi, n * sizeof(double));
    }
    if (ok && (w == 0 || (wr != NULL && wi != NULL))) {
        fcp_status s =
            fcp_execute(plan, n, in_place ? outr : xr, in_place ? outi : xi, outr, outi, w, wr, wi);
        FCPT_CHECK(t, s == FCP_OK);
        if (s != FCP_OK) {
            fprintf(stderr, "%s: fcp_execute says %s\n", name, fcp_status_name(s));
        } else if (!comparable(yr, yi, n)) {
            ++*overflowing;
        } else {
            double err = rel_err(outr, outi, yr, yi, xr, xi, n);
            if (!(err <= 1e-12))
                fprintf(stderr, "%s: C and model outputs differ by %g (n = %llu)\n", name, err,
                        (unsigned long long)n);
            FCPT_CHECK(t, err <= 1e-12);
            ++*compared;
        }
    }
    free(xr), free(xi), free(yr), free(yi), free(outr), free(outi), free(wr), free(wi);
}

FCPT_CASE(load_corpus_matches_model)
{
    const char *dir = corpus_dir();
    char path[1024];
    snprintf(path, sizeof path, "%s/index.tsv", dir);
    FILE *index = fopen(path, "r");
    if (index == NULL)
        fprintf(stderr, "no corpus at %s (tools/load_corpus.py makes it)\n", dir);
    FCPT_CHECK(t, index != NULL);
    if (index == NULL)
        return;
    char name[256];
    char want[32];
    char first_work_mismatch[256] = "";
    unsigned long long n = 0;
    unsigned long long want_work = 0;
    int blobs = 0, compared = 0, overflowing = 0, mismatches = 0;
    int work_mismatches = 0, too_large = 0;
    while (fscanf(index, "%255s %31s %llu %llu", name, want, &n, &want_work) == 4) {
        ++blobs;
        snprintf(path, sizeof path, "%s/%s.blob", dir, name);
        size_t len = 0;
        uint8_t *blob = read_all(path, &len);
        FCPT_CHECK(t, blob != NULL);
        if (blob == NULL)
            continue;
        const uint64_t asize = fcp_arena_size(len);
        void *arena = asize != 0 ? aligned_alloc(FCP_ARENA_ALIGN, asize) : NULL;
        FCPT_CHECK(t, arena != NULL);
        const fcp_plan *plan = NULL;
        fcp_status s = arena != NULL ? fcp_load(len, blob, asize, arena, &plan) : FCP_E_NULL;
        char got[16];
        rule_of(s, got);
        if (strcmp(got, want) != 0) {
            ++mismatches;
            fprintf(stderr, "%s: fcp_load says %s, the model %s\n", name, fcp_status_name(s), want);
        } else if (s == FCP_OK) {
            FCPT_CHECK(t, plan != NULL && fcp_plan_n(plan) == n);
            if (plan != NULL) {
                const uint64_t w = fcp_plan_work(plan);
                if (w != want_work && work_mismatches++ == 0)
                    snprintf(first_work_mismatch, sizeof first_work_mismatch, "%s", name);
                if (w > CORPUS_MAX_EXEC_WORK || want_work > CORPUS_MAX_EXEC_WORK)
                    ++too_large;
                else
                    run_and_compare(t, plan, dir, name, n, &compared, &overflowing);
            }
        } else {
            FCPT_CHECK(t, plan == NULL);
        }
        free(arena);
        free(blob);
    }
    fclose(index);
    printf("# %d blobs, %d executed and compared, %d with overflowing values\n", blobs, compared,
           overflowing);
    if (work_mismatches != 0)
        fprintf(stderr, "%d OK blobs: fcp_plan_work differs from the model's W(P) (first: %s)\n",
                work_mismatches, first_work_mismatch);
    if (too_large != 0)
        fprintf(stderr, "%d OK blobs not executed: W(P) above 2^20\n", too_large);
    FCPT_CHECK(t, mismatches == 0);
    FCPT_CHECK(t, work_mismatches == 0);
    FCPT_CHECK(t, too_large == 0);
    FCPT_CHECK(t, blobs > 1000);
    FCPT_CHECK(t, compared > 500);
    FCPT_CHECK(t, overflowing < compared / 20 + 1);
}

/* ---- Plans built field by field (docs/format.md section 2) ------------------------------ */

enum { HB_DFT = 1, HB_ZERO = 4, HB_GENERIC = 4, HB_AFFINE = 1 };

/* v, little-endian, in the width bytes at p. */
static void put_le(uint8_t *p, uint64_t v, unsigned width)
{
    for (unsigned k = 0; k < width; ++k)
        p[k] = (uint8_t)(v >> (8u * k));
}

/* A slot of an op with at most one loop: stride is strides[0]. Kind 0 is NONE. */
typedef struct hand_slot {
    uint8_t kind;
    uint8_t target;
    uint32_t off;
    uint32_t inner;
    uint32_t stride;
} hand_slot;

/* An op with one loop of count >= 2 (ndims 1). */
typedef struct hand_op {
    uint8_t opcode;
    uint8_t radix;
    uint8_t flags;
    uint32_t count;
    hand_slot dst;
    hand_slot src;
    hand_slot aux;
} hand_op;

/* The blob of a plan with IN and OUT of length n, one SCRATCH (buffer 2) of scratch_len >= 1
 * elements at work_off 0, one COMPLEX table (table 0) of table_len >= 1 zero values (the verifier
 * never reads table values), and the ops; malloc'd at its exact size, which goes to *len. */
static uint8_t *hand_blob(uint32_t n, uint32_t scratch_len, uint32_t table_len, const hand_op *ops,
                          unsigned n_ops, size_t *len)
{
    const size_t off_tables = 64u + 3u * 16u;
    const size_t off_ops = off_tables + 24u;
    const size_t off_data = off_ops + 128u * n_ops;
    const size_t total = off_data + 16u * (size_t)table_len;
    uint8_t *b = calloc(total, 1);
    if (b == NULL)
        return NULL;
    memcpy(b, "FCP1", 4);
    put_le(b + 4, 1, 2);            /* version */
    put_le(b + 6, 64, 2);           /* header_size */
    put_le(b + 8, total, 8);        /* total_size */
    put_le(b + 16, n, 4);           /* n */
    put_le(b + 24, scratch_len, 4); /* work_elems: just the SCRATCH */
    b[28] = 3;                      /* n_buffers */
    b[29] = 1;                      /* n_tables */
    put_le(b + 30, n_ops, 2);
    put_le(b + 32, 64, 4);
    put_le(b + 36, off_tables, 4);
    put_le(b + 40, off_ops, 4);
    put_le(b + 44, off_data, 4);
    put_le(b + 64 + 4, n, 4); /* buffer 0: IN */
    b[80] = 1;                /* buffer 1: OUT */
    put_le(b + 80 + 4, n, 4);
    b[96] = 2; /* buffer 2: SCRATCH at work_off 0 */
    put_le(b + 96 + 4, scratch_len, 4);
    b[off_tables] = 1; /* table 0: COMPLEX */
    put_le(b + off_tables + 4, table_len, 4);
    put_le(b + off_tables + 16, off_data, 8);
    for (unsigned k = 0; k < n_ops; ++k) {
        const hand_op *o = &ops[k];
        uint8_t *r = b + off_ops + 128u * k;
        r[0] = o->opcode;
        r[1] = o->radix;
        r[2] = o->flags;
        r[3] = 1; /* ndims */
        put_le(r + 4, o->count, 4);
        put_le(r + 8, 1, 4);
        put_le(r + 12, 1, 4);
        put_le(r + 16, 1, 4);
        const hand_slot *slots[3] = {&o->dst, &o->src, &o->aux};
        for (unsigned j = 0; j < 3; ++j) {
            const hand_slot *s = slots[j];
            uint8_t *q = r + 32u + 32u * j;
            if (s->kind == 0)
                continue;
            q[0] = s->kind;
            q[1] = s->target;
            put_le(q + 4, s->off, 4);
            put_le(q + 8, s->inner, 4);
            put_le(q + 12, s->stride, 4);
        }
    }
    *len = total;
    return b;
}

/* fcp_load's status for a blob, with fcp_plan_work and fcp_plan_work_elems on FCP_OK. */
static fcp_status hand_load(const uint8_t *blob, size_t len, uint64_t *work, uint64_t *work_elems)
{
    *work = 0;
    *work_elems = 0;
    if (blob == NULL)
        return FCP_E_NULL;
    const uint64_t asize = fcp_arena_size(len);
    void *arena = asize != 0 ? aligned_alloc(FCP_ARENA_ALIGN, asize) : NULL;
    if (arena == NULL)
        return FCP_E_NULL;
    const fcp_plan *plan = NULL;
    const fcp_status s = fcp_load(len, blob, asize, arena, &plan);
    if (s == FCP_OK && plan != NULL) {
        *work = fcp_plan_work(plan);
        *work_elems = fcp_plan_work_elems(plan);
    }
    free(arena);
    return s;
}

/* W1 charges a GENERIC DFT r^2 element-steps per invocation (docs/format.md section 5): its
 * direct sum does r multiply-adds for each of its r outputs. D1 tiles DST densely, so one op has
 * r * prod(counts) <= 2^28 and r^2 * prod(counts) <= 2^34: a single op cannot pass the cap, and
 * the first plan needs two. Every plan here has n = 64, a SCRATCH of 2^28 elements and a table of
 * 64 roots. Op g is a GENERIC r = 64 DFT with 2^22 invocations that writes the whole SCRATCH from
 * IN[0, 64) (SRC stride 0): 2^34 element-steps (2^28 at r per invocation). Op z zeroes OUT: 64.
 * Nothing is executed. */
FCPT_CASE(load_w1_charges_generic_r_squared)
{
    const hand_op g = {
        .opcode = HB_DFT,
        .radix = 64,
        .flags = HB_GENERIC,
        .count = UINT32_C(1) << 22,
        .dst = {.kind = HB_AFFINE, .target = 2, .off = 0, .inner = 1, .stride = 64},
        .src = {.kind = HB_AFFINE, .target = 0, .off = 0, .inner = 1, .stride = 0},
        .aux = {.kind = HB_AFFINE, .target = 0, .off = 0, .inner = 1, .stride = 0},
    };
    const hand_op z = {
        .opcode = HB_ZERO,
        .radix = 1,
        .count = 64,
        .dst = {.kind = HB_AFFINE, .target = 1, .off = 0, .inner = 0, .stride = 1},
    };
    const struct {
        hand_op ops[3];
        unsigned n_ops;
        fcp_status want;
        const char *what;
    } cases[] = {
        {{g, g, z}, 3, FCP_E_W1_WORK, "g, g, z: W = 2^35 + 64 (2^29 + 64 at r per invocation)"},
        {{g, z}, 2, FCP_E_W1_WORK, "g, z: W = 2^34 + 64"},
        {{g}, 1, FCP_E_F1_OUT, "g: W = 2^34 passes W1, OUT is never written"},
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
        size_t len = 0;
        uint8_t *blob = hand_blob(64, UINT32_C(1) << 28, 64, cases[c].ops, cases[c].n_ops, &len);
        uint64_t work = 0;
        uint64_t work_elems = 0;
        const fcp_status s = hand_load(blob, len, &work, &work_elems);
        if (s != cases[c].want)
            fprintf(stderr, "%s: fcp_load says %s, want %s\n", cases[c].what, fcp_status_name(s),
                    fcp_status_name(cases[c].want));
        FCPT_CHECK(t, s == cases[c].want);
        free(blob);
    }
}

/* fcp_plan_work of a small plan with a GENERIC op, against the sum by hand. n = 12, SCRATCH S of
 * 12 elements. Op 0: GENERIC r = 3 DFT, 4 invocations, IN[4j + b] -> S[4k + b]: 4 * 3^2 = 36.
 * Op 1: radix-4 codelet, 3 invocations, S[4a + j] -> OUT[4a + k]: 3 * 4 = 12. W(P) = 48 (it was
 * 24 with r per GENERIC invocation). The GENERIC op is staged past S: work_elems 12 + 128. */
FCPT_CASE(load_work_counts_generic_r_squared)
{
    const hand_op ops[2] = {
        {
            .opcode = HB_DFT,
            .radix = 3,
            .flags = HB_GENERIC,
            .count = 4,
            .dst = {.kind = HB_AFFINE, .target = 2, .off = 0, .inner = 4, .stride = 1},
            .src = {.kind = HB_AFFINE, .target = 0, .off = 0, .inner = 4, .stride = 1},
            .aux = {.kind = HB_AFFINE, .target = 0, .off = 0, .inner = 1, .stride = 0},
        },
        {
            .opcode = HB_DFT,
            .radix = 4,
            .count = 3,
            .dst = {.kind = HB_AFFINE, .target = 1, .off = 0, .inner = 1, .stride = 4},
            .src = {.kind = HB_AFFINE, .target = 2, .off = 0, .inner = 1, .stride = 4},
        },
    };
    size_t len = 0;
    uint8_t *blob = hand_blob(12, 12, 3, ops, 2, &len);
    uint64_t work = 0;
    uint64_t work_elems = 0;
    const fcp_status s = hand_load(blob, len, &work, &work_elems);
    if (s != FCP_OK || work != 48)
        fprintf(stderr, "fcp_load says %s, fcp_plan_work %llu, want FCP_OK and 48\n",
                fcp_status_name(s), (unsigned long long)work);
    FCPT_CHECK(t, s == FCP_OK);
    FCPT_CHECK(t, work == 4 * 3 * 3 + 3 * 4);
    FCPT_CHECK(t, work_elems == 12 + 128);
    free(blob);
}

/* The smallest valid plan: one radix-2 DFT, IN -> OUT (n = 2), built by hand. */
static size_t tiny_blob(uint8_t b[224])
{
    memset(b, 0, 224);
    memcpy(b, "FCP1", 4);
    b[4] = 1;             /* version */
    b[6] = 64;            /* header_size */
    b[8] = 224;           /* total_size */
    b[16] = 2;            /* n */
    b[28] = 2;            /* n_buffers */
    b[30] = 1;            /* n_ops */
    b[32] = 64;           /* off_buffers */
    b[36] = 96;           /* off_tables */
    b[40] = 96;           /* off_ops */
    b[44] = 224;          /* off_data */
    b[64] = 0, b[68] = 2; /* buffer 0: IN, len 2 */
    b[80] = 1, b[84] = 2; /* buffer 1: OUT, len 2 */
    uint8_t *op = b + 96;
    op[0] = 1, op[1] = 2; /* DFT, radix 2, ndims 0 */
    op[4] = op[8] = op[12] = op[16] = 1;
    op[32] = 1, op[33] = 1, op[40] = 1; /* DST: AFFINE OUT, inner 1 */
    op[64] = 1, op[65] = 0, op[72] = 1; /* SRC: AFFINE IN, inner 1 */
    return 224;
}

/* ---- O3, D1 and F1 against a list of the addresses --------------------------------------- */

/* One op that writes OUT, the rest of the plan valid: ZERO (e = 1) or a radix-e DFT whose SRC is
 * IN[0] over and over. */
typedef struct geometry {
    uint32_t e;
    uint32_t ndims;
    uint32_t counts[4];
    uint32_t strides[4];
    uint32_t inner;
    uint32_t off;
} geometry;

enum { GEO_MAX = 1024 }; /* more than the largest address any geometry below has, plus 2 */

/* What fcp_load must say when OUT has n elements, from the addresses themselves: the op's one write
 * goes past OUT (O3), or is not every element of [off, last] once (D1), or leaves some of OUT
 * unwritten (F1). hits[a] is how often the op writes element a, and last the largest a. */
static fcp_status geometry_status(const uint8_t *hits, uint32_t off, uint32_t last, uint32_t n)
{
    if (last >= n)
        return FCP_E_O3_BOUNDS;
    for (uint32_t a = off; a <= last; ++a)
        if (hits[a] != 1)
            return FCP_E_D1_DENSE;
    return off == 0 && last == n - 1 ? FCP_OK : FCP_E_F1_OUT;
}

typedef struct geometry_totals {
    uint64_t loads;
    uint64_t wrong;
    uint64_t seen[4]; /* OK, O3, D1, F1 */
} geometry_totals;

static void geometry_try(geometry_totals *tot, const geometry *g, uint64_t asize, void *arena)
{
    uint8_t hits[GEO_MAX] = {0};
    uint32_t last = 0;
    uint32_t i[4];
    for (i[0] = 0; i[0] < g->counts[0]; ++i[0])
        for (i[1] = 0; i[1] < g->counts[1]; ++i[1])
            for (i[2] = 0; i[2] < g->counts[2]; ++i[2])
                for (i[3] = 0; i[3] < g->counts[3]; ++i[3])
                    for (uint32_t j = 0; j < g->e; ++j) {
                        uint32_t a = g->off + j * g->inner;
                        for (unsigned d = 0; d < 4; ++d)
                            a += i[d] * g->strides[d];
                        hits[a] += hits[a] < 2; /* 2 stands for "more than once" */
                        last = a > last ? a : last;
                    }

    uint8_t b[224];
    (void)tiny_blob(b);
    uint8_t *op = b + 96;
    op[3] = (uint8_t)g->ndims;
    put_le(op + 40, g->inner, 4);
    put_le(op + 36, g->off, 4);
    for (unsigned d = 0; d < 4; ++d) {
        put_le(op + 4 + 4 * d, g->counts[d], 4);
        put_le(op + 44 + 4 * d, g->strides[d], 4);
    }
    if (g->e == 1) {
        op[0] = HB_ZERO;
        memset(op + 64, 0, 32); /* no SRC */
    }
    op[1] = (uint8_t)g->e;
    op[72] = 0; /* SRC inner */

    /* OUT one element too short, just long enough, and one element longer. */
    for (uint32_t n = last; n <= last + 2; ++n) {
        if (n == 0)
            continue;
        put_le(b + 16, n, 4);
        put_le(b + 68, n, 4);
        put_le(b + 84, n, 4);
        const fcp_plan *plan = NULL;
        const fcp_status got = fcp_load(sizeof b, b, asize, arena, &plan);
        const fcp_status want = geometry_status(hits, g->off, last, n);
        if (got != want && tot->wrong++ == 0)
            fprintf(stderr,
                    "fcp_load says %s, the addresses say %s: n %u, e %u, inner %u, off %u, "
                    "(count, stride) (%u, %u) (%u, %u) (%u, %u) (%u, %u)\n",
                    fcp_status_name(got), fcp_status_name(want), n, g->e, g->inner, g->off,
                    g->counts[0], g->strides[0], g->counts[1], g->strides[1], g->counts[2],
                    g->strides[2], g->counts[3], g->strides[3]);
        ++tot->loads;
        ++tot->seen[want == FCP_OK            ? 0
                    : want == FCP_E_O3_BOUNDS ? 1
                    : want == FCP_E_D1_DENSE  ? 2
                                              : 3];
    }
}

/* fcp_load against the addresses written out, for every op of these shapes, with off 0 and 1, and
 * inner from the same list as the strides (0 when e is 1):
 *   - no loop, e 1 to 3: inner 0 to 14;
 *   - 1 loop, e 1 to 3: counts 2 to 5, strides 0 to 14;
 *   - 2 loops, e 1 to 3: counts 2 to 4, strides 0 to 12;
 *   - 3 loops, e 1 to 2: counts 2 to 3, strides 0, 1, 2, 3, 4, 6, 8, 9, 12 and 18;
 *   - 4 loops, e 1 to 2: count 2, strides 0, 1, 2, 3, 4, 8 and 16.
 *
 * D1 is stated on the sorted (stride, count) pairs, so this is where "each element of
 * [off, off + extent) exactly once" is compared with what the rule accepts, both ways round. */
FCPT_CASE(load_geometry_matches_the_addresses)
{
    static const uint32_t dense15[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    static const uint32_t some10[] = {0, 1, 2, 3, 4, 6, 8, 9, 12, 18};
    static const uint32_t some7[] = {0, 1, 2, 3, 4, 8, 16};
    static const struct {
        const uint32_t *strides;
        uint32_t n_strides;
        uint32_t max_count;
        uint32_t max_e;
    } shapes[5] = {{dense15, 15, 1, 3},
                   {dense15, 15, 5, 3},
                   {dense15, 13, 4, 3},
                   {some10, 10, 3, 2},
                   {some7, 7, 2, 2}};
    const uint64_t asize = fcp_arena_size(224);
    void *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
    FCPT_CHECK(t, arena != NULL);
    if (arena == NULL)
        return;
    geometry_totals tot = {0};
    for (uint32_t nd = 0; nd <= 4; ++nd) {
        const uint32_t ns = shapes[nd].n_strides;
        const uint32_t nc = nd == 0 ? 1 : shapes[nd].max_count - 1;
        uint32_t choices = 1; /* of nd (count, stride) pairs */
        for (uint32_t d = 0; d < nd; ++d)
            choices *= nc * ns;
        for (uint32_t e = 1; e <= shapes[nd].max_e; ++e)
            for (uint32_t in = 0; in < (e == 1 ? 1 : ns); ++in)
                for (uint32_t off = 0; off <= 1; ++off)
                    for (uint32_t v = 0; v < choices; ++v) {
                        geometry g = {.e = e,
                                      .ndims = nd,
                                      .counts = {1, 1, 1, 1},
                                      .inner = shapes[nd].strides[in],
                                      .off = off};
                        uint32_t rest = v;
                        for (uint32_t d = 0; d < nd; ++d) {
                            g.counts[d] = 2 + rest % nc;
                            rest /= nc;
                            g.strides[d] = shapes[nd].strides[rest % ns];
                            rest /= ns;
                        }
                        geometry_try(&tot, &g, asize, arena);
                    }
    }
    free(arena);
    printf("# %llu plans: OK %llu, O3 %llu, D1 %llu, F1 %llu\n", (unsigned long long)tot.loads,
           (unsigned long long)tot.seen[0], (unsigned long long)tot.seen[1],
           (unsigned long long)tot.seen[2], (unsigned long long)tot.seen[3]);
    FCPT_CHECK(t, tot.wrong == 0);
    for (unsigned k = 0; k < 4; ++k)
        FCPT_CHECK(t, tot.seen[k] > 0);
}

FCPT_CASE(load_argument_checks)
{
    uint8_t b[224];
    size_t len = tiny_blob(b);
    const uint64_t asize = fcp_arena_size(len);
    FCPT_CHECK(t, asize > 0 && asize % FCP_ARENA_ALIGN == 0);
    FCPT_CHECK(t, fcp_arena_size(FCP_MAX_BLOB_BYTES) > FCP_MAX_BLOB_BYTES);
    FCPT_CHECK(t, fcp_arena_size(FCP_MAX_BLOB_BYTES + 1) == 0);
    uint8_t *arena = aligned_alloc(FCP_ARENA_ALIGN, asize + FCP_ARENA_ALIGN);
    FCPT_CHECK(t, arena != NULL);
    if (arena == NULL)
        return;
    const fcp_plan *plan = (const fcp_plan *)(uintptr_t)1;
    FCPT_CHECK(t, fcp_load(len, b, asize, arena, NULL) == FCP_E_NULL);
    FCPT_CHECK(t, fcp_load(len, NULL, asize, arena, &plan) == FCP_E_NULL && plan == NULL);
    FCPT_CHECK(t, fcp_load(len, b, asize, NULL, &plan) == FCP_E_NULL);
    FCPT_CHECK(t, fcp_load(FCP_MAX_BLOB_BYTES + 1, b, asize, arena, &plan) == FCP_E_BLOB_SIZE);
    FCPT_CHECK(t, fcp_load(FCP_MAX_BLOB_BYTES, b, asize, arena, &plan) == FCP_E_ARENA_SIZE);
    FCPT_CHECK(t, fcp_load(len, b, asize, arena + 8, &plan) == FCP_E_ARENA_ALIGN);
    FCPT_CHECK(t, fcp_load(len, b, asize - 1, arena, &plan) == FCP_E_ARENA_SIZE);
    FCPT_CHECK(t, fcp_load(len, b, asize, arena, &plan) == FCP_OK && plan != NULL);
    FCPT_CHECK(t, fcp_plan_n(plan) == 2 && fcp_plan_work(plan) == 2 &&
                      fcp_plan_work_elems(plan) == 0 && fcp_plan_flags(plan) == 0);
    /* The loaded plan is independent of the blob: changing the blob afterwards does nothing. */
    memset(b, 0xFF, sizeof b);
    double xr[2] = {1, 2}, xi[2] = {3, 5}, yr[2], yi[2];
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, yr, yi, 0, NULL, NULL) == FCP_OK);
    FCPT_CHECK(t, yr[0] == 3 && yi[0] == 8 && yr[1] == -1 && yi[1] == -2);
    free(arena);
}

/* An arena has room for the blob, and for the ops that a blob of its length can hold: one more for
 * every 128 bytes, up to 4096 of them. */
FCPT_CASE(load_arena_size)
{
    const uint64_t cap = 64 + 128 * 4096;
    FCPT_CHECK(t, fcp_arena_size(cap) - fcp_arena_size(64) > (cap - 64) + 4096 * sizeof(fcp_op_d));
    FCPT_CHECK(t, fcp_arena_size(cap + 12800) - fcp_arena_size(cap) == 12800);
    /* Nothing is written past the size it names (the sanitizer builds check that), for a blob with
     * as many ops as its length allows, and for one that is shorter than a header. */
    for (size_t len = 0; len <= 224; len += 16) {
        uint8_t b[224];
        (void)tiny_blob(b);
        const uint64_t asize = fcp_arena_size(len);
        void *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
        const fcp_plan *plan = NULL;
        FCPT_CHECK(t, arena != NULL);
        FCPT_CHECK(t, arena == NULL || fcp_load(len, b, asize, arena, &plan) ==
                                           (len < 64    ? FCP_E_H1_HEADER
                                            : len < 224 ? FCP_E_H2_SIZE_FLAGS
                                                        : FCP_OK));
        free(arena);
    }
}

/* fcp_execute on six arrays of two elements: in_re, in_im, out_re, out_im, work_re, work_im. */
static fcp_status execute_six(const fcp_plan *plan, double *const p[6])
{
    return fcp_execute(plan, 2, p[0], p[1], p[2], p[3], 2, p[4], p[5]);
}

/* Each of the six arrays missing, not aligned, overlapping another one and at the end of the
 * address space, for a plan that has a work area, out of place and in place (where in is out). */
FCPT_CASE(execute_array_checks)
{
    for (unsigned in_place = 0; in_place < 2; ++in_place) {
        uint8_t b[224];
        const size_t len = tiny_blob(b);
        b[24] = 2; /* work_elems */
        if (in_place) {
            b[20] = FCP_PLAN_IN_PLACE;
            b[96 + 65] = 1; /* SRC is OUT */
        }
        const uint64_t asize = fcp_arena_size(len);
        void *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
        const fcp_plan *plan = NULL;
        FCPT_CHECK(t, arena != NULL);
        if (arena == NULL)
            return;
        FCPT_CHECK(t, fcp_load(len, b, asize, arena, &plan) == FCP_OK);
        FCPT_CHECK(t, plan != NULL && fcp_plan_work_elems(plan) == 2);

        double buf[28] = {0};
        double *p[6], *q[6];
        /* Next to each other in both orders, where nothing overlaps. */
        for (unsigned k = 0; k < 6; ++k) {
            p[k] = buf + 2 * k;
            q[k] = buf + 2 * (5 - k);
        }
        if (in_place)
            p[0] = p[2], p[1] = p[3], q[0] = q[2], q[1] = q[3];
        FCPT_CHECK(t, execute_six(plan, p) == FCP_OK);
        FCPT_CHECK(t, execute_six(plan, q) == FCP_OK);
        FCPT_CHECK(t, fcp_execute(plan, 2, p[0], p[1], p[2], p[3], 1, p[4], p[5]) ==
                          FCP_E_EXEC_LENGTH);

        /* From here on with two elements between them. */
        for (unsigned k = 0; k < 6; ++k)
            p[k] = buf + 2 + 4 * k;
        if (in_place) {
            FCPT_CHECK(t, execute_six(plan, p) == FCP_E_EXEC_ALIAS);
            p[0] = p[2];
            FCPT_CHECK(t, execute_six(plan, p) == FCP_E_EXEC_ALIAS);
            p[0] = buf + 2, p[1] = p[3];
            FCPT_CHECK(t, execute_six(plan, p) == FCP_E_EXEC_ALIAS);
            p[0] = p[2];
        }
        FCPT_CHECK(t, execute_six(plan, p) == FCP_OK);
        for (unsigned k = 0; k < 6; ++k) {
            memcpy(q, p, sizeof q);
            q[k] = NULL;
            FCPT_CHECK(t, execute_six(plan, q) == FCP_E_NULL);
            q[k] = (double *)(void *)((char *)p[k] + 4);
            FCPT_CHECK(t, execute_six(plan, q) == FCP_E_EXEC_ALIGN);
            q[k] = (double *)(UINTPTR_MAX - 7);
            FCPT_CHECK(t, execute_six(plan, q) == FCP_E_EXEC_ALIAS);
            for (unsigned other = in_place ? 2 : 0; other < 6; ++other) {
                if (other == k)
                    continue;
                for (int by = -1; by <= 1; ++by) {
                    q[k] = p[other] + by;
                    if (in_place && (k == 2 || k == 3))
                        q[k - 2] = q[k];
                    /* In place, an array for in that is not out's is an error too, and in = out is
                     * not one. */
                    const int same = in_place && k < 2 && other == k + 2 && by == 0;
                    FCPT_CHECK(t, execute_six(plan, q) == (same ? FCP_OK : FCP_E_EXEC_ALIAS));
                }
            }
        }
        /* The tag alone, with the address of the plan as fcp_load left it. */
        ((struct fcp_plan *)arena)->tag ^= 1;
        FCPT_CHECK(t, execute_six(plan, p) == FCP_E_EXEC_PLAN);
        free(arena);
    }
}

FCPT_CASE(execute_argument_checks)
{
    uint8_t b[224];
    size_t len = tiny_blob(b);
    const uint64_t asize = fcp_arena_size(len);
    uint8_t *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
    FCPT_CHECK(t, arena != NULL);
    if (arena == NULL)
        return;
    const fcp_plan *plan = NULL;
    FCPT_CHECK(t, fcp_load(len, b, asize, arena, &plan) == FCP_OK);
    double buf[16] = {0};
    double *xr = buf, *xi = buf + 2, *yr = buf + 4, *yi = buf + 6;
    FCPT_CHECK(t, fcp_execute(NULL, 2, xr, xi, yr, yi, 0, NULL, NULL) == FCP_E_NULL);
    FCPT_CHECK(t, fcp_execute(plan, 3, xr, xi, yr, yi, 0, NULL, NULL) == FCP_E_EXEC_LENGTH);
    FCPT_CHECK(t, fcp_execute(plan, 2, NULL, xi, yr, yi, 0, NULL, NULL) == FCP_E_NULL);
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, yr, yi, 4, NULL, NULL) == FCP_E_NULL);
    FCPT_CHECK(t, fcp_execute(plan, 2, (const double *)((const char *)xr + 4), xi, yr, yi, 0, NULL,
                              NULL) == FCP_E_EXEC_ALIGN);
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, xr, yi, 0, NULL, NULL) == FCP_E_EXEC_ALIAS);
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, buf + 1, yi, 0, NULL, NULL) == FCP_E_EXEC_ALIAS);
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, yr, xi, 0, NULL, NULL) == FCP_E_EXEC_ALIAS);
    /* This plan uses no work area, so overlapping work arrays are never touched. */
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, yr, yi, 2, buf + 8, buf + 7) == FCP_OK);
    FCPT_CHECK(t, fcp_execute(plan, 2, xr, xi, yr, yi, 2, buf + 8, buf + 10) == FCP_OK);
    /* A copy of the arena is not a plan: fcp_execute refuses it. */
    uint8_t *moved = aligned_alloc(FCP_ARENA_ALIGN, asize);
    FCPT_CHECK(t, moved != NULL);
    if (moved != NULL) {
        memcpy(moved, arena, asize);
        FCPT_CHECK(t, fcp_execute((const fcp_plan *)(void *)moved, 2, xr, xi, yr, yi, 0, NULL,
                                  NULL) == FCP_E_EXEC_PLAN);
        free(moved);
    }
    /* A failed load leaves no plan behind in the arena. */
    b[0] = 'X';
    FCPT_CHECK(t, fcp_load(len, b, asize, arena, &plan) == FCP_E_H1_HEADER && plan == NULL);
    FCPT_CHECK(t, fcp_execute((const fcp_plan *)(void *)arena, 2, xr, xi, yr, yi, 0, NULL, NULL) ==
                      FCP_E_EXEC_PLAN);
    free(arena);
}
