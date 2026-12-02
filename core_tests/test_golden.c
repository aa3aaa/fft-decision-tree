/* test_golden.c: fcp_load and fcp_execute on the golden blobs of core_tests/golden/ (its README.md
 * says what the files are and when they may change).
 *
 * The corpus of test_load.c is written at test time from tools/fmt_model.py, so it follows a change
 * made in the core and the model together. These files are fixed bytes with fixed expectations: for
 * every row of MANIFEST.tsv the file has this SHA-256, fcp_load returns this status (the number and
 * the name are both written down), and a plan that loads has these header values, this W(P), and
 * outputs within 8*u*L of the double-double reference (docs/plan.md section 3). Blobs, arenas and
 * buffers are allocated at their exact sizes, and the work and output arrays start as NaN, as in
 * test_load.c, with which this file shares no code.
 */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fcp/fcp.h"

#ifndef FCP_GOLDEN_DIR_DEFAULT
#define FCP_GOLDEN_DIR_DEFAULT "golden"
#endif

/* A golden plan runs up to this W(P). One above it is only loaded, and has no vector file. */
#define GOLDEN_MAX_EXEC_WORK (UINT64_C(1) << 20)

static const char *golden_dir(void)
{
    const char *d = getenv("FCP_GOLDEN_DIR");
    return d != NULL ? d : FCP_GOLDEN_DIR_DEFAULT;
}

/* A failure, with the file (or manifest line) it is about. */
static void fail(fcpt_ctx *t, const char *file, const char *what)
{
    fprintf(stderr, "%s: %s: %s\n", t->test, file, what);
    ++t->failures;
}

static FILE *open_golden(const char *file, const char *mode)
{
    char path[1024];
    const int len = snprintf(path, sizeof path, "%s/%s", golden_dir(), file);
    return len > 0 && (size_t)len < sizeof path ? fopen(path, mode) : NULL;
}

/* The file's bytes in a malloc'd block of exactly `bytes`, or NULL if it has any other size. */
static uint8_t *read_exactly(const char *file, uint64_t bytes)
{
    FILE *f = open_golden(file, "rb");
    if (f == NULL)
        return NULL;
    uint8_t *buf = bytes != 0 ? malloc(bytes) : NULL;
    if (buf != NULL && (fread(buf, 1, bytes, f) != bytes || fgetc(f) != EOF || ferror(f) != 0)) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}

/* ---- SHA-256 (FIPS 180-4) ---------------------------------------------------------------- */

static uint32_t rotr(uint32_t v, unsigned k)
{
    return v >> k | v << (32u - k);
}

static void sha256_block(uint32_t h[8], const uint8_t p[64])
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
               (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
    for (size_t i = 16; i < 64; ++i)
        w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) +
               w[i - 7] + (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
    uint32_t s[8]; /* a to h */
    memcpy(s, h, sizeof s);
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t t1 = s[7] + (rotr(s[4], 6) ^ rotr(s[4], 11) ^ rotr(s[4], 25)) +
                            ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
        const uint32_t t2 = (rotr(s[0], 2) ^ rotr(s[0], 13) ^ rotr(s[0], 22)) +
                            ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        memmove(s + 1, s, 7 * sizeof s[0]);
        s[4] += t1;
        s[0] = t1 + t2;
    }
    for (size_t i = 0; i < 8; ++i)
        h[i] += s[i];
}

/* The digest as 64 lower-case hex digits. */
static void sha256_hex(const uint8_t *data, uint64_t len, char out[65])
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint64_t rest = len % 64;
    for (uint64_t at = 0; at < len - rest; at += 64)
        sha256_block(h, data + at);
    uint8_t tail[128] = {0}; /* the rest, a 1 bit, zeros, the length in bits */
    memcpy(tail, data + (len - rest), rest);
    tail[rest] = 0x80;
    const uint64_t tail_len = rest < 56 ? 64 : 128;
    for (unsigned i = 0; i < 8; ++i)
        tail[tail_len - 1 - i] = (uint8_t)(len * 8 >> (8 * i));
    for (uint64_t at = 0; at < tail_len; at += 64)
        sha256_block(h, tail + at);
    for (size_t i = 0; i < 8; ++i)
        snprintf(out + 8 * i, 9, "%08x", (unsigned)h[i]);
}

/* ---- The manifest ------------------------------------------------------------------------ */

enum {
    F_FILE,
    F_BYTES,
    F_SHA256,
    F_STATUS,
    F_NAME,
    F_N,
    F_FLAGS,
    F_WORK_ELEMS,
    F_WORK,
    F_L,
    F_IO,
    F_SOURCE,
    N_FIELDS
};

static const char manifest_header[] =
    "file\tbytes\tsha256\tstatus\tname\tn\tflags\twork_elems\twork\tL\tio\tsource\n";

/* Splits a line at its tabs, in place. 0 unless it ends in '\n' and has N_FIELDS fields, none of
 * them empty. */
static int split_line(char *line, char *field[N_FIELDS])
{
    char *end = strchr(line, '\n');
    if (end == NULL)
        return 0;
    *end = '\0';
    char *p = line;
    for (int i = 0; i < N_FIELDS; ++i) {
        field[i] = p;
        char *tab = strchr(p, '\t');
        if ((tab == NULL) != (i == N_FIELDS - 1) || *p == '\0' || tab == p)
            return 0;
        if (tab != NULL) {
            *tab = '\0';
            p = tab + 1;
        }
    }
    return 1;
}

/* A decimal number that is the whole field. */
static int parse_u64(const char *field, uint64_t *v)
{
    char *end = NULL;
    errno = 0;
    const unsigned long long got = strtoull(field, &end, 10);
    *v = got;
    return field[0] >= '0' && field[0] <= '9' && *end == '\0' && errno == 0;
}

static int is_dash(const char *field)
{
    return strcmp(field, "-") == 0;
}

/* A vector file is known by its name, so that a '-' for the status cannot skip a blob. */
static int is_vectors(const char *file)
{
    const size_t n = strlen(file);
    return n > 3 && strcmp(file + n - 3, ".io") == 0;
}

/* ---- Running a plan ---------------------------------------------------------------------- */

static double *nan_array(uint64_t n)
{
    double *a = malloc(n != 0 ? n * sizeof(double) : sizeof(double));
    for (uint64_t k = 0; a != NULL && k < n; ++k)
        a[k] = NAN;
    return a;
}

/* A vector file: exactly n lines "x_re x_im y_re y_im" of C hex floats, all finite. */
static int read_vectors(const char *file, uint64_t n, double *const col[4])
{
    FILE *f = open_golden(file, "r");
    if (f == NULL)
        return 0;
    int ok = 1;
    char line[256];
    for (uint64_t k = 0; ok && k < n; ++k) {
        ok = fgets(line, sizeof line, f) != NULL;
        const char *p = line;
        for (int c = 0; ok && c < 4; ++c) {
            char *end = NULL;
            col[c][k] = strtod(p, &end);
            ok = end != p && *end == (c < 3 ? ' ' : '\n') && isfinite(col[c][k]);
            p = end + 1;
        }
    }
    ok = ok && fgetc(f) == EOF && ferror(f) == 0;
    fclose(f);
    return ok;
}

/* Runs the plan on x and compares with y, the reference output rounded to double:
 * ||out - y||_2 <= bound * ||y||_2 over the real and imaginary parts together. The project's bound
 * is 8*u*L, u = 2^-53, against the reference itself. Rounding the reference to y moved it by at
 * most u*||y||, so with 2u taken off, (8L - 2)u, a pass here implies the project's. L = 0 (n = 1)
 * means no arithmetic that rounds, and the output must equal y. */
static void run_and_compare(fcpt_ctx *t, const char *file, const fcp_plan *plan, const char *io,
                            uint64_t depth)
{
    const uint64_t n = fcp_plan_n(plan);
    const uint64_t w = fcp_plan_work_elems(plan);
    const int in_place = (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
    double *v[4] = {nan_array(n), nan_array(n), nan_array(n), nan_array(n)}; /* x, y */
    double *outr = nan_array(n), *outi = nan_array(n);
    double *wr = w != 0 ? nan_array(w) : NULL, *wi = w != 0 ? nan_array(w) : NULL;
    if (!v[0] || !v[1] || !v[2] || !v[3] || !outr || !outi || (w != 0 && (!wr || !wi))) {
        fail(t, file, "out of memory");
    } else if (!read_vectors(io, n, v)) {
        fail(t, file, "its vector file is missing or does not hold n lines of four numbers");
    } else {
        if (in_place) {
            memcpy(outr, v[0], n * sizeof(double));
            memcpy(outi, v[1], n * sizeof(double));
        }
        const fcp_status s = fcp_execute(plan, n, in_place ? outr : v[0], in_place ? outi : v[1],
                                         outr, outi, w, wr, wi);
        double num = 0;
        double den = 0;
        for (uint64_t k = 0; k < n; ++k) {
            const double er = outr[k] - v[2][k], ei = outi[k] - v[3][k];
            num += er * er + ei * ei;
            den += v[2][k] * v[2][k] + v[3][k] * v[3][k];
        }
        const double bound = depth != 0 ? (8.0 * (double)depth - 2.0) * 0x1p-53 : 0.0;
        if (s != FCP_OK)
            fail(t, file, fcp_status_name(s));
        else if (!(num <= bound * bound * den)) { /* a NaN fails */
            fprintf(stderr, "%s: error %g, bound %g\n", file, sqrt(num / den), bound);
            fail(t, file, "the output is not within the bound of the reference");
        }
    }
    for (int c = 0; c < 4; ++c)
        free(v[c]);
    free(outr), free(outi), free(wr), free(wi);
}

/* ---- The cases --------------------------------------------------------------------------- */

/* Loads the blob and checks every column of its row that fcp_load and the plan answer. Returns the
 * status, or FCP_E_INTERNAL if there is no arena. */
static fcp_status check_blob(fcpt_ctx *t, char *const field[N_FIELDS], const uint8_t *blob,
                             uint64_t len, int *ran)
{
    const char *file = field[F_FILE];
    const uint64_t asize = fcp_arena_size(len);
    void *arena = asize != 0 ? aligned_alloc(FCP_ARENA_ALIGN, asize) : NULL;
    if (arena == NULL) {
        fail(t, file, "no arena");
        return FCP_E_INTERNAL;
    }
    const fcp_plan *plan = NULL;
    const fcp_status s = fcp_load(len, blob, asize, arena, &plan);
    uint64_t want = 0;
    if (!parse_u64(field[F_STATUS], &want) || s != want ||
        strcmp(fcp_status_name(s), field[F_NAME]) != 0) {
        fprintf(stderr, "%s: fcp_load says %u %s, the manifest %s %s\n", file, (unsigned)s,
                fcp_status_name(s), field[F_STATUS], field[F_NAME]);
        fail(t, file, "wrong status");
    } else if (s != FCP_OK) {
        if (plan != NULL)
            fail(t, file, "rejected, but the plan is not NULL");
        for (int i = F_N; i <= F_IO; ++i)
            if (!is_dash(field[i]))
                fail(t, file, "a column of a blob that does not load is not '-'");
    } else if (plan == NULL) {
        fail(t, file, "loaded, but the plan is NULL");
    } else {
        const uint64_t got[4] = {fcp_plan_n(plan), fcp_plan_flags(plan), fcp_plan_work_elems(plan),
                                 fcp_plan_work(plan)};
        static const char *const what[4] = {"wrong n", "wrong flags", "wrong work_elems",
                                            "wrong W(P)"};
        for (int i = 0; i < 4; ++i) {
            uint64_t v = 0;
            if (!parse_u64(field[F_N + i], &v) || got[i] != v)
                fail(t, file, what[i]);
        }
        uint64_t depth = 0;
        const int runs = got[3] <= GOLDEN_MAX_EXEC_WORK;
        if (runs == is_dash(field[F_IO]) || runs == is_dash(field[F_L]) ||
            (runs && !parse_u64(field[F_L], &depth))) {
            fail(t, file, "L and io are for exactly the plans with W(P) <= 2^20");
        } else if (runs) {
            run_and_compare(t, file, plan, field[F_IO], depth);
            ++*ran;
        }
    }
    free(arena);
    return s;
}

FCPT_CASE(golden_blobs)
{
    FILE *manifest = open_golden("MANIFEST.tsv", "r");
    if (manifest == NULL) {
        fail(t, golden_dir(), "no MANIFEST.tsv");
        return;
    }
    char line[1024];
    if (fgets(line, sizeof line, manifest) == NULL || strcmp(line, manifest_header) != 0)
        fail(t, "MANIFEST.tsv", "its first line is not the column names");
    char seen[64] = {0};
    int files = 0, blobs = 0, ran = 0;
    for (int at = 2; fgets(line, sizeof line, manifest) != NULL; ++at) {
        char *field[N_FIELDS];
        uint64_t bytes = 0;
        if (!split_line(line, field) || !parse_u64(field[F_BYTES], &bytes)) {
            fprintf(stderr, "MANIFEST.tsv: line %d\n", at);
            fail(t, "MANIFEST.tsv", "not a full row of 12 fields");
            continue;
        }
        ++files;
        uint8_t *data = read_exactly(field[F_FILE], bytes);
        if (data == NULL) {
            fail(t, field[F_FILE], "missing, unreadable, or not of this size");
            continue;
        }
        char hex[65];
        sha256_hex(data, bytes, hex);
        if (strcmp(hex, field[F_SHA256]) != 0)
            fail(t, field[F_FILE], "wrong SHA-256");
        if (is_vectors(field[F_FILE])) { /* read by the plans that use it */
            for (int i = F_STATUS; i <= F_IO; ++i)
                if (!is_dash(field[i]))
                    fail(t, field[F_FILE], "a column of a vector file is not '-'");
        } else {
            ++blobs;
            const fcp_status s = check_blob(t, field, data, bytes, &ran);
            if (s < sizeof seen)
                seen[s] = 1;
        }
        free(data);
    }
    if (ferror(manifest) != 0)
        fail(t, "MANIFEST.tsv", "a read error");
    fclose(manifest);
    /* Every status a blob can give, so that a missing, empty or cut manifest fails too. */
    for (fcp_status s = 0; s < sizeof seen; ++s) {
        if ((s == FCP_OK || (s >= 16 && s <= 38)) && !seen[s]) {
            fprintf(stderr, "no golden blob gave status %u\n", (unsigned)s);
            fail(t, "MANIFEST.tsv", "a status has no golden blob");
        }
    }
    printf("# %d golden files, %d blobs loaded, %d run\n", files, blobs, ran);
}

/* The cap on ops from both sides, in memory, because a blob of 4096 ops is larger than all the
 * golden files together. copy-1-fwd.blob has no table and one op, so its op record ends the blob
 * and can be repeated there: every copy writes OUT[0] again, and W(P) counts each. */
FCPT_CASE(golden_op_limit)
{
    enum { OP_AT = 96, OP_LEN = 128, ONE = OP_AT + OP_LEN };
    uint8_t *one = read_exactly("copy-1-fwd.blob", ONE);
    if (one == NULL) {
        fail(t, "copy-1-fwd.blob", "missing, unreadable, or not of 224 bytes");
        return;
    }
    static const struct {
        uint32_t n_ops;
        fcp_status want;
    } cases[] = {{1, FCP_OK}, {4096, FCP_OK}, {4097, FCP_E_H3_LIMITS}};
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
        const uint32_t n_ops = cases[c].n_ops;
        const uint32_t len = OP_AT + OP_LEN * n_ops;
        const uint64_t asize = fcp_arena_size(len);
        uint8_t *blob = malloc(len);
        void *arena = aligned_alloc(FCP_ARENA_ALIGN, asize);
        FCPT_CHECK(t, blob != NULL && arena != NULL);
        if (blob != NULL && arena != NULL) {
            memcpy(blob, one, OP_AT);
            for (uint32_t k = 0; k < n_ops; ++k)
                memcpy(blob + OP_AT + (size_t)OP_LEN * k, one + OP_AT, OP_LEN);
            for (unsigned b = 0; b < 4; ++b) {
                blob[8 + b] = blob[44 + b] = (uint8_t)(len >> (8 * b)); /* total_size, off_data */
                if (b < 2)
                    blob[30 + b] = (uint8_t)(n_ops >> (8 * b));
            }
            const fcp_plan *plan = NULL;
            const fcp_status s = fcp_load(len, blob, asize, arena, &plan);
            if (s != cases[c].want)
                fprintf(stderr, "%u ops: fcp_load says %s\n", (unsigned)n_ops, fcp_status_name(s));
            FCPT_CHECK(t, s == cases[c].want);
            FCPT_CHECK(t, (plan != NULL) == (s == FCP_OK));
            FCPT_CHECK(t, plan == NULL || fcp_plan_work(plan) == n_ops);
        }
        free(arena);
        free(blob);
    }
    free(one);
}
