/* test_load.c: fcp_load and fcp_execute.
 *
 * load_corpus_matches_model is the differential test against tools/fmt_model.py: for every blob
 * of the corpus that tools/load_corpus.py writes (a CTest fixture), fcp_load must name the same
 * first failing rule as the model, and on OK fcp_execute must reproduce the model's output.
 * Blobs, arenas and buffers are allocated at their exact sizes, so the sanitizer and
 * -fbounds-safety builds catch any access past them, and the work and output arrays start as
 * NaN, so a read of an element no op wrote shows up in the result. The other cases cover the
 * argument checks, which no blob can reach.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fcp/fcp.h"

#ifndef FCP_CORPUS_DIR_DEFAULT
#define FCP_CORPUS_DIR_DEFAULT "load-corpus"
#endif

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

/* max_k |got_k - want_k| / max_k |want_k|; infinity if got has a NaN. */
static double rel_err(const double *gr, const double *gi, const double *wr, const double *wi,
                      uint64_t n)
{
    double num = 0;
    double den = 0;
    for (uint64_t k = 0; k < n; ++k) {
        if (isnan(gr[k]) || isnan(gi[k]))
            return INFINITY;
        num = fmax(num, fmax(fabs(gr[k] - wr[k]), fabs(gi[k] - wi[k])));
        den = fmax(den, fmax(fabs(wr[k]), fabs(wi[k])));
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
            double err = rel_err(outr, outi, yr, yi, n);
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
    unsigned long long n = 0;
    int blobs = 0, compared = 0, overflowing = 0, mismatches = 0;
    while (fscanf(index, "%255s %31s %llu", name, want, &n) == 3) {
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
            if (plan != NULL)
                run_and_compare(t, plan, dir, name, n, &compared, &overflowing);
        } else {
            FCPT_CHECK(t, plan == NULL);
        }
        free(arena);
        free(blob);
    }
    fclose(index);
    printf("# %d blobs, %d executed and compared, %d with overflowing values\n", blobs, compared,
           overflowing);
    FCPT_CHECK(t, mismatches == 0);
    FCPT_CHECK(t, blobs > 1000);
    FCPT_CHECK(t, compared > 500);
    FCPT_CHECK(t, overflowing < compared / 20 + 1);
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

FCPT_CASE(load_argument_checks)
{
    uint8_t b[224];
    size_t len = tiny_blob(b);
    const uint64_t asize = fcp_arena_size(len);
    FCPT_CHECK(t, asize > 0 && asize % FCP_ARENA_ALIGN == 0);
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
