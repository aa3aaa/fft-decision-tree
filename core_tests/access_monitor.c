/* access_monitor.c: every load and store of the core while it runs, against docs/format.md.
 *
 * The core is built here a second time, at -O0 and with clang's -fsanitize=thread, which puts a
 * call before each load and store and turns struct copies and fills into calls too.
 * ThreadSanitizer's runtime is not linked: the functions it would supply are below, and check what
 * they are told against the caller's blob, which this file decodes on its own (op_at). Loads and
 * stores of a local variable whose address does not escape get no call.
 *
 * While fcp_load runs:
 *   - each byte of the blob is read exactly once, so there is no second fetch, and none is written;
 *   - every other access is to the arena, to the caller's plan pointer or to the stack;
 *   - the number of accesses is bounded by the blob's length and the number of ops (check_load).
 *
 * While fcp_execute runs:
 *   - the ops run once each, in order;
 *   - every store is to the buffer that the op's DST names, and an op writes no element twice (D1);
 *   - every load of an array is from the buffer that SRC or AUX names, of an element whose last
 *     write was to that buffer (I1; S2 and S1, or another buffer's op would own it) and not by this
 *     op (A1, A2);
 *   - every load of a table is inside a table that the op names (O3, O4);
 *   - a staging element is read only by the op that wrote it;
 *   - each op makes exactly the loads and stores that docs/format.md section 5 charges it for, the
 *     element-steps add up to W(P), and at the end the ops have written every element of OUT (F1).
 *
 * An access that breaks one of these is reported even if it changes no output and lands in memory
 * that an address sanitizer allows: a table's neighbour, another SCRATCH buffer, the decoded ops.
 *
 * Usage: access_monitor GOLDEN_DIR [DIR...]
 *        access_monitor --one DIR NAME
 * GOLDEN_DIR is core_tests/golden, whose blobs the controls below use. --one checks the blob
 * DIR/NAME alone, for tools/rule_witness.py: it prints each kind of violation the first time it
 * happens, so that a crash after it does not lose it, and then the status of fcp_load and whether
 * the plan ran.
 */
#define _DEFAULT_SOURCE /* glibc's dirent.h, with -std=c17 */
#include <dirent.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fcp/fcp.h"
#include "plan.h"

/* A plan is run up to this W(P) and this many elements of SCRATCH. One above it is only loaded. */
#define MAX_EXEC_WORK (UINT64_C(1) << 20)

/* Spare elements on both sides of each array, so that the controls below stay in our memory. */
#define SLACK 64u

/* ---- The blob, decoded from docs/format.md ----------------------------------------------- */

static uint64_t le(const uint8_t *p, unsigned width)
{
    uint64_t v = 0;
    while (width-- > 0)
        v = v << 8 | p[width];
    return v;
}

typedef struct op {
    uint32_t opcode, r, generic, tw, staged;
    uint32_t dst, src, aux;        /* targets */
    uint32_t dst_table, src_table; /* index tables, or NONE */
    uint32_t aux_table;            /* a COMPLEX table, or NONE */
    uint64_t e0, e1;               /* elements per invocation of DST and SRC */
    uint64_t invocations;
} op;
#define NONE UINT32_MAX

static op op_at(const uint8_t *blob, uint64_t k)
{
    const uint8_t *o = blob + le(blob + 40, 4) + 128 * k;
    op p = {.opcode = o[0], .r = o[1], .dst = o[33], .src = o[65], .aux = o[97]};
    p.generic = p.opcode == 1 && (o[2] & 4) != 0;
    p.tw = p.opcode == 1 && (o[2] & 3) != 0;
    p.dst_table = o[32] == 2 ? o[34] : NONE;
    p.src_table = o[64] == 2 ? o[66] : NONE;
    p.aux_table = p.opcode == 2 || p.generic || p.tw ? p.aux : NONE;
    p.staged = p.opcode == 1 && (p.generic || p.dst_table != NONE || p.src_table != NONE);
    p.e0 = p.opcode == 1 ? p.r : 1;
    p.e1 = p.opcode == 4 ? 0 : p.e0;
    p.invocations = 1;
    for (unsigned d = 0; d < 4; ++d)
        p.invocations *= le(o + 4 + 4 * d, 4);
    return p;
}

/* The bytes of table t's data within the blob. */
static void table_at(const uint8_t *blob, uint32_t t, uint64_t *off, uint64_t *bytes)
{
    const uint8_t *e = blob + le(blob + 36, 4) + 24 * (uint64_t)t;
    *off = le(e + 16, 8);
    *bytes = (e[0] == 1 ? 16u : 4u) * le(e + 4, 4);
}

/* ---- The state --------------------------------------------------------------------------- */

enum { OFF, LOADING, RUNNING };
enum { STORES, LOADS, TABLE, INDEX, STAGE_STORES, STAGE_LOADS, KINDS };

/* One array of doubles: the real or the imaginary parts of IN, OUT or the work area. */
typedef struct array {
    const double *at;
    uint64_t n;
    uint8_t *owner;  /* 1 + the buffer that the last write was to, 0 for none */
    uint32_t *wrote; /* 1 + the op that made the last write, 0 for none */
} array;

static struct {
    int phase;
    uintptr_t stack_top; /* the frame of the function that called the core */
    const uint8_t *blob;
    uint64_t blob_len;
    const uint8_t *arena;
    uint64_t arena_size;
    const struct fcp_plan *plan;
    const void *out_param;
    uint8_t *reads; /* LOADING: how often each byte of the blob was read, up to 255 */
    uint64_t accesses, interval_loads;
    array a[6];    /* RUNNING: IN, OUT, work, each re and im */
    uint64_t next; /* the op that has not started yet */
    op now;        /* the op before it */
    uint64_t count[KINDS];
    uint64_t steps;
    uint64_t violations;
    char first[256];
} m;

static int one; /* --one */

/* --one prints each kind of violation once: two messages are of one kind when they differ only in
 * their numbers. Past the table's size, every message is printed. */
static struct {
    char key[32][sizeof m.first];
    unsigned kinds;
} printed;

static void print_once(const char *text)
{
    char key[sizeof m.first];
    size_t k = 0;
    for (const char *p = text; *p != '\0' && k + 1 < sizeof key; ++p)
        if (*p < '0' || *p > '9')
            key[k++] = *p;
        else if (k == 0 || key[k - 1] != '#')
            key[k++] = '#';
    key[k] = '\0';
    for (unsigned i = 0; i < printed.kinds; ++i)
        if (strcmp(printed.key[i], key) == 0)
            return;
    if (printed.kinds < sizeof printed.key / sizeof printed.key[0])
        memcpy(printed.key[printed.kinds++], key, sizeof key);
    printf("violation: %s\n", text);
    fflush(stdout);
}

static void violation(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void violation(const char *format, ...)
{
    if (m.violations++ != 0 && !one)
        return;
    char text[sizeof m.first];
    va_list ap;
    va_start(ap, format);
    const int phase = m.phase;
    m.phase = OFF;
    vsnprintf(text, sizeof text, format, ap);
    if (m.violations == 1)
        memcpy(m.first, text, sizeof text);
    if (one)
        print_once(text);
    m.phase = phase;
    va_end(ap);
}

static int within(uintptr_t a, uint64_t size, const void *base, uint64_t bytes)
{
    const uintptr_t b = (uintptr_t)base;
    return a >= b && a - b < bytes && bytes - (a - b) >= size;
}

/* ---- fcp_load ---------------------------------------------------------------------------- */

static void while_loading(uintptr_t a, uint64_t size, int store)
{
    ++m.accesses;
    if (within(a, size, m.blob, m.blob_len)) {
        const uint64_t at = a - (uintptr_t)m.blob;
        if (store)
            violation("a store to byte %llu of the blob", (unsigned long long)at);
        for (uint64_t k = at; k < at + size; ++k)
            m.reads[k] = (uint8_t)(m.reads[k] + (m.reads[k] < 255));
    } else if (within(a, size, m.arena, m.arena_size)) {
        const uint64_t ops = m.blob_len < 64 ? 0 : (m.blob_len - 64) / 128;
        const uint64_t cap = 2 * (ops < FCP_MAX_OPS ? ops : FCP_MAX_OPS) + 2;
        if (!store && a - (uintptr_t)m.arena >= m.arena_size - (24 * cap + 63) / 64 * 64)
            ++m.interval_loads;
    } else if (!within(a, size, m.out_param, sizeof(void *))) {
        violation("a %s of %llu bytes outside the blob, the arena and the stack",
                  store ? "store" : "load", (unsigned long long)size);
    }
}

/* ---- fcp_execute ------------------------------------------------------------------------- */

/* Is element e of array i part of this buffer? */
static int in_buffer(uint32_t buffer, unsigned i, uint64_t e)
{
    if (buffer < 2)
        return i / 2 == buffer;
    const uint8_t *b = m.blob + 64 + 16 * (uint64_t)buffer;
    const uint64_t off = le(b + 8, 4);
    return i / 2 == 2 && e >= off && e - off < le(b + 4, 4);
}

static void array_access(unsigned i, uint64_t off, uint64_t size, int store)
{
    static const char *const name[6] = {"IN re", "IN im", "OUT re", "OUT im", "work re", "work im"};
    array *x = &m.a[i];
    const uint64_t e = off / 8;
    const uint32_t stamp = (uint32_t)m.next;
    const char *what = NULL;
    if (size != 8 || off % 8 != 0) {
        what = "is not one double";
    } else if (m.next == 0) {
        what = "comes before the first op";
    } else if (i / 2 == 2 && e >= le(m.blob + 24, 4)) { /* past work_elems: the staging area */
        ++m.count[store ? STAGE_STORES : STAGE_LOADS];
        if (!m.now.staged)
            what = "is in the staging area, and the op does not use it";
        else if (!store && x->wrote[e] != stamp)
            what = "reads a staging element that this op has not written";
        if (store)
            x->wrote[e] = stamp;
    } else if (store) {
        ++m.count[STORES];
        if (!in_buffer(m.now.dst, i, e))
            what = "is outside DST's buffer";
        else if (x->wrote[e] == stamp)
            what = "writes the element a second time in one op";
        x->owner[e] = (uint8_t)(m.now.dst + 1);
        x->wrote[e] = stamp;
    } else {
        ++m.count[LOADS];
        const int src = m.now.e1 != 0 && in_buffer(m.now.src, i, e);
        const int aux = m.now.opcode == 6 && in_buffer(m.now.aux, i, e);
        if (!src && !aux)
            what = "is outside the buffers of SRC and AUX";
        else if (!(src && x->owner[e] == m.now.src + 1) && !(aux && x->owner[e] == m.now.aux + 1))
            what = x->owner[e] == 0 ? "reads an element that nothing has written"
                                    : "reads an element that another buffer wrote last";
        else if (x->wrote[e] == stamp)
            what = "reads an element that this op has already written";
    }
    if (what != NULL)
        violation("op %lld: the %s of element %llu of %s %s", (long long)m.next - 1,
                  store ? "store" : "load", (unsigned long long)e, name[i], what);
}

/* The op's accesses, against what docs/format.md section 5 charges it for. */
static void end_op(void)
{
    static const char *const name[KINDS] = {
        "stores to arrays",          "loads from arrays",          "loads from a COMPLEX table",
        "loads from an index table", "stores to the staging area", "loads from the staging area"};
    if (m.next == 0)
        return;
    const op *o = &m.now;
    const uint64_t v = o->invocations;
    const uint64_t rr = (uint64_t)o->r * o->r;
    uint64_t want[KINDS] = {0};
    want[STORES] = 2 * o->e0 * v;
    want[LOADS] = 2 * o->e1 * v + (o->opcode == 6 ? 2 * v : 0);
    want[TABLE] = o->generic ? 2 * rr * v : (o->aux_table != NONE ? 2 * o->e0 * v : 0);
    want[INDEX] = ((o->dst_table != NONE ? o->e0 : 0) + (o->src_table != NONE ? o->e1 : 0)) * v;
    if (o->staged) { /* SRC to block A; the codelet on A, or the direct sum from A to B; to DST */
        want[STAGE_STORES] = 4 * (uint64_t)o->r * v;
        want[STAGE_LOADS] = (o->generic ? 2 * rr + 2 * (uint64_t)o->r : 4 * (uint64_t)o->r) * v;
    }
    for (unsigned k = 0; k < KINDS; ++k) {
        if (m.count[k] != want[k])
            violation("op %lld: %llu %s, and the format says %llu", (long long)m.next - 1,
                      (unsigned long long)m.count[k], name[k], (unsigned long long)want[k]);
        m.count[k] = 0;
    }
    m.steps += (o->generic ? rr : (o->e0 > o->e1 ? o->e0 : o->e1)) * v;
}

static void arena_access(uint64_t off, uint64_t size, int store)
{
    const uint64_t n_ops = le(m.blob + 30, 2);
    if (store) {
        violation("a store to byte %llu of the arena", (unsigned long long)off);
    } else if (off + size <= sizeof(struct fcp_plan)) {
        /* the plan's header values */
    } else if (off >= m.plan->ops_off && off + size <= m.plan->ops_off + n_ops * sizeof(fcp_op_d)) {
        const uint64_t k = (off - m.plan->ops_off) / sizeof(fcp_op_d);
        if (k == m.next && (off - m.plan->ops_off) % sizeof(fcp_op_d) == 0) {
            end_op();
            m.now = op_at(m.blob, k);
            ++m.next;
        } else if (k + 1 != m.next) {
            violation("op %lld: a load from the record of op %llu", (long long)m.next - 1,
                      (unsigned long long)k);
        }
    } else {
        const uint32_t tables[3] = {m.now.aux_table, m.now.dst_table, m.now.src_table};
        for (unsigned i = 0; m.next != 0 && i < 3; ++i) {
            uint64_t at = 0, bytes = 0;
            if (tables[i] == NONE)
                continue;
            table_at(m.blob, tables[i], &at, &bytes);
            at += m.plan->blob_off;
            const uint64_t width = i == 0 ? 8 : 4;
            if (off >= at && off + size <= at + bytes && size == width && (off - at) % width == 0) {
                ++m.count[i == 0 ? TABLE : INDEX];
                return;
            }
        }
        uint32_t other = NONE; /* the table it is in, if any */
        for (uint32_t t = 0; t < m.blob[29]; ++t) {
            uint64_t at = 0, bytes = 0;
            table_at(m.blob, t, &at, &bytes);
            at += m.plan->blob_off;
            if (off >= at && off + size <= at + bytes)
                other = t;
        }
        if (other == NONE)
            violation("op %lld: a load from byte %llu of the arena, which is in no table that it "
                      "names, and in no other table",
                      (long long)m.next - 1, (unsigned long long)off);
        else
            violation("op %lld: a load from byte %llu of the arena, which is in no table that it "
                      "names, but in table %u",
                      (long long)m.next - 1, (unsigned long long)off, other);
    }
}

static void while_running(uintptr_t a, uint64_t size, int store)
{
    for (unsigned i = 0; i < 6; ++i) {
        if (within(a, 1, m.a[i].at, 8 * m.a[i].n)) {
            array_access(i, a - (uintptr_t)m.a[i].at, size, store);
            return;
        }
    }
    if (within(a, size, m.arena, m.arena_size))
        arena_access(a - (uintptr_t)m.arena, size, store);
    else
        violation("op %lld: a %s of %llu bytes outside the arrays, the arena and the stack",
                  (long long)m.next - 1, store ? "store" : "load", (unsigned long long)size);
}

/* ---- What the compiler calls ------------------------------------------------------------- */

static void on_access(const void *p, uint64_t size, int store)
{
    const uintptr_t a = (uintptr_t)p;
    if (m.phase == OFF || size == 0 ||
        (a >= (uintptr_t)__builtin_frame_address(0) && a < m.stack_top))
        return;
    if (m.phase == LOADING)
        while_loading(a, size, store);
    else
        while_running(a, size, store);
}

void __tsan_init(void);
void __tsan_init(void) {}
void __tsan_func_entry(void *caller);
void __tsan_func_entry(void *caller)
{
    (void)caller;
}
void __tsan_func_exit(void);
void __tsan_func_exit(void) {}

#define ACCESS(name, size, store)                                                                  \
    void __tsan_##name##size(void *p);                                                             \
    void __tsan_##name##size(void *p)                                                              \
    {                                                                                              \
        on_access(p, size, store);                                                                 \
    }
#define ACCESSES(size)                                                                             \
    ACCESS(read, size, 0)                                                                          \
    ACCESS(write, size, 1)                                                                         \
    ACCESS(unaligned_read, size, 0)                                                                \
    ACCESS(unaligned_write, size, 1)
ACCESSES(1)
ACCESSES(2)
ACCESSES(4)
ACCESSES(8)
ACCESSES(16)

void *__tsan_memcpy(void *d, const void *s, size_t n);
void *__tsan_memcpy(void *d, const void *s, size_t n)
{
    on_access(s, n, 0);
    on_access(d, n, 1);
    return memcpy(d, s, n);
}
void *__tsan_memmove(void *d, const void *s, size_t n);
void *__tsan_memmove(void *d, const void *s, size_t n)
{
    on_access(s, n, 0);
    on_access(d, n, 1);
    return memmove(d, s, n);
}
void *__tsan_memset(void *d, int c, size_t n);
void *__tsan_memset(void *d, int c, size_t n)
{
    on_access(d, n, 1);
    return memset(d, c, n);
}

/* ---- The calls --------------------------------------------------------------------------- */

static void *need(void *p)
{
    if (p == NULL) {
        fprintf(stderr, "access_monitor: out of memory\n");
        exit(2);
    }
    return p;
}

static __attribute__((noinline)) fcp_status call_load(uint64_t asize, void *arena,
                                                      const fcp_plan **plan)
{
    m.stack_top = (uintptr_t)__builtin_frame_address(0);
    m.phase = LOADING;
    const fcp_status s = fcp_load(m.blob_len, m.blob, asize, arena, plan);
    m.phase = OFF;
    return s;
}

static __attribute__((noinline)) fcp_status call_execute(const fcp_plan *plan, double *const x[6],
                                                         uint64_t n, uint64_t w)
{
    m.stack_top = (uintptr_t)__builtin_frame_address(0);
    m.phase = RUNNING;
    const fcp_status s = fcp_execute(plan, n, x[0], x[1], x[2], x[3], w, x[4], x[5]);
    m.phase = OFF;
    return s;
}

/* Loads the blob under the monitor, into a new arena. */
static fcp_status load(const uint8_t *blob, uint64_t len, void **arena, const fcp_plan **plan)
{
    const fcp_plan **out =
        need(malloc(sizeof *out)); /* not on the stack, to be told apart from it */
    *out = NULL;
    memset(&m, 0, sizeof m);
    m.blob = blob;
    m.blob_len = len;
    m.arena_size = fcp_arena_size(len);
    *arena = need(aligned_alloc(FCP_ARENA_ALIGN, m.arena_size));
    m.arena = *arena;
    m.out_param = out;
    m.reads = need(calloc(len + 1, 1));
    const fcp_status s = call_load(m.arena_size, *arena, out);
    for (uint64_t k = 0; k < len; ++k)
        if (m.reads[k] != 1)
            violation("byte %llu of the blob is read %u times", (unsigned long long)k, m.reads[k]);
    free(m.reads);
    m.reads = NULL;
    *plan = *out;
    free(out);
    if (s == FCP_OK && memcmp((const uint8_t *)*arena + (*plan)->blob_off, blob, len) != 0)
        violation("the arena's copy of the blob is not the blob");
    return s;
}

/* Runs a loaded plan under the monitor. The blob is the one it was loaded from. */
static void execute(const fcp_plan *plan)
{
    const uint64_t n = fcp_plan_n(plan);
    const uint64_t w = fcp_plan_work_elems(plan);
    const int in_place = (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
    double *memory[6], *x[6];
    m.plan = plan;
    for (unsigned i = 0; i < 6; ++i) {
        const uint64_t size = i < 4 ? n : w;
        memory[i] = need(malloc((size + 2 * SLACK) * sizeof(double)));
        x[i] = memory[i] + SLACK;
        for (uint64_t e = 0; e < size + 2 * SLACK; ++e)
            memory[i][e] = (double)(e % 7) - 3.0;
        array *a = &m.a[i];
        a->at = x[i];
        a->n = in_place && i < 2 ? 0 : size;
        a->owner = need(calloc(size + 1, sizeof *a->owner));
        a->wrote = need(calloc(size + 1, sizeof *a->wrote));
        if (i < 2 || (in_place && i < 4)) /* the input */
            memset(a->owner, (int)(i / 2 + 1), size);
    }
    if (in_place) {
        x[0] = x[2];
        x[1] = x[3];
    }
    const fcp_status s = call_execute(plan, x, n, w);
    end_op();
    if (s != FCP_OK)
        violation("fcp_execute says %s", fcp_status_name(s));
    if (m.next != le(m.blob + 30, 2))
        violation("%llu ops ran", (unsigned long long)m.next);
    if (m.steps != fcp_plan_work(plan))
        violation("%llu element-steps, and W(P) is %llu", (unsigned long long)m.steps,
                  (unsigned long long)fcp_plan_work(plan));
    for (unsigned i = 2; i < 4; ++i)
        for (uint64_t e = 0; e < n; ++e)
            if (m.a[i].wrote[e] == 0)
                violation("no op has written element %llu of OUT", (unsigned long long)e);
    for (unsigned i = 0; i < 6; ++i)
        free(memory[i]), free(m.a[i].owner), free(m.a[i].wrote);
}

/* ---- The checks -------------------------------------------------------------------------- */

static struct {
    uint64_t blobs, ran, steps, failures;
    double most_per_byte; /* accesses of fcp_load other than loads of an interval */
} total;

static void report(const char *name)
{
    if (m.violations != 0) {
        printf("%s: %llu violations, the first: %s\n", name, (unsigned long long)m.violations,
               m.first);
        ++total.failures;
    }
}

/* fcp_load ends because its work is bounded. Each op looks at every interval that I1 holds at most
 * four times (SRC, AUX, and one write or two), and op k meets at most 2k + 1 of them. The final
 * look of F1 meets at most 2 n_ops + 1. A look is at most 3 loads. Everything else is linear in the
 * blob. */
static void check_load(void)
{
    const uint64_t n = m.blob_len < 64 ? 0 : (m.blob_len - 64) / 128;
    if (m.interval_loads > 3 * (4 * n * n + 2 * n + 1))
        violation("%llu loads of intervals for at most %llu ops",
                  (unsigned long long)m.interval_loads, (unsigned long long)n);
    const double rest = (double)(m.accesses - m.interval_loads) / (double)(m.blob_len + 1);
    if (rest > total.most_per_byte)
        total.most_per_byte = rest;
    if (rest > 32)
        violation("%.1f accesses for each byte of the blob", rest);
}

static void check_blob(const char *name, const uint8_t *blob, uint64_t len)
{
    void *arena = NULL;
    const fcp_plan *plan = NULL;
    const fcp_status s = load(blob, len, &arena, &plan);
    check_load();
    ++total.blobs;
    const char *what = s == FCP_OK ? "above the limits" : "not run";
    if (s == FCP_OK && fcp_plan_work(plan) <= MAX_EXEC_WORK &&
        fcp_plan_work_elems(plan) <= MAX_EXEC_WORK) {
        execute(plan);
        ++total.ran;
        total.steps += m.steps;
        what = "run";
    }
    if (one)
        printf("%s, %s\n", fcp_status_name(s), what);
    report(name);
    free(arena);
}

static uint8_t *read_file(const char *dir, const char *name, uint64_t *len)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "access_monitor: cannot open %s\n", path);
        exit(2);
    }
    uint64_t size = 0, cap = 4096;
    uint8_t *b = need(malloc(cap));
    for (size_t got = 0; (got = fread(b + size, 1, cap - size, f)) != 0;) {
        size += got;
        if (size == cap)
            b = need(realloc(b, cap *= 2));
    }
    fclose(f);
    *len = size;
    return need(realloc(b, size + 1));
}

/* Every file in `dir` with the extension .blob, and every one without an extension: the golden
 * blobs, tools/load_corpus.py's, and a fuzzer's corpus. */
static uint64_t check_directory(const char *dir)
{
    DIR *d = opendir(dir);
    if (d == NULL)
        return 0;
    uint64_t blobs = 0;
    for (const struct dirent *e; (e = readdir(d)) != NULL;) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot != NULL && strcmp(dot, ".blob") != 0)
            continue;
        uint64_t len = 0;
        uint8_t *blob = read_file(dir, e->d_name, &len);
        check_blob(e->d_name, blob, len);
        free(blob);
        ++blobs;
    }
    closedir(d);
    return blobs;
}

static void put(uint8_t *p, uint64_t v, unsigned width)
{
    for (; width > 0; --width, v >>= 8)
        *p++ = (uint8_t)v;
}

/* The plan that costs I1 the most: each op adds to a value of OUT itself, and writes one that
 * touches no other. So op k looks four times at each of the 2k + 1 intervals. F1 rejects it, after
 * all that. */
static void check_most_intervals(void)
{
    enum { OPS = 1024, AT = 96, LEN = AT + 128 * OPS };
    uint8_t *b = need(calloc(LEN, 1));
    const uint32_t n = 2 * OPS;
    memcpy(b, "FCP1", 4);
    put(b + 4, 1, 2), put(b + 6, 64, 2), put(b + 8, LEN, 8), put(b + 16, n, 4);
    b[28] = 2;
    put(b + 30, OPS, 2), put(b + 32, 64, 4), put(b + 36, AT, 4), put(b + 40, AT, 4);
    put(b + 44, LEN, 4);
    put(b + 68, n, 4);
    b[80] = 1;
    put(b + 84, n, 4);
    for (uint32_t k = 0; k < OPS; ++k) {
        uint8_t *o = b + AT + 128 * k;
        o[0] = k == 0 ? 3 : 6; /* COPY from IN, then ADDB of the value before it to itself */
        o[1] = 1;
        for (unsigned d = 0; d < 4; ++d)
            put(o + 4 + 4 * d, 1, 4);
        o[32] = o[64] = 1;
        o[33] = 1;
        put(o + 36, 2 * k, 4);
        if (k != 0) {
            o[65] = o[96] = o[97] = 1;
            put(o + 68, 2 * k - 2, 4);
            put(o + 100, 2 * k - 2, 4);
        }
    }
    void *arena = NULL;
    const fcp_plan *plan = NULL;
    const fcp_status s = load(b, LEN, &arena, &plan);
    check_load();
    const uint64_t looks = 4 * (uint64_t)OPS * OPS;
    if (s != FCP_E_F1_OUT || m.interval_loads < looks - looks / 8)
        violation("%s after %llu loads of intervals; expected FCP_E_F1_OUT, and %llu looks",
                  fcp_status_name(s), (unsigned long long)m.interval_loads,
                  (unsigned long long)looks);
    printf("# %d ops, %llu loads of intervals\n", OPS, (unsigned long long)m.interval_loads);
    report("the most intervals");
    free(arena);
    free(b);
}

/* ---- The controls ------------------------------------------------------------------------ */

/* One field of a decoded op is changed after fcp_load, so fcp_execute does something else than the
 * blob says, and the monitor must say what. */
static void check_controls(const char *golden)
{
#define FIELD(f) offsetof(fcp_op_d, f)
    static const struct {
        const char *file;
        uint32_t op;
        size_t field;
        uint32_t value;
        const char *says;
    } controls[] = {
        {"copy-1-fwd.blob", 0, FIELD(dst.off), 1, "outside the arrays"},
        {"copy-1-fwd.blob", 0, FIELD(src.off), 1, "outside the arrays"},
        {"copy-1-fwd.blob", 0, FIELD(src.target), 1, "outside the buffers of SRC and AUX"},
        {"copy-1-fwd.blob", 0, FIELD(counts[0]), 2, "a second time in one op"},
        {"copy-1-fwd.blob", 0, FIELD(opcode), FCP_OP_ZERO, "0 loads from arrays"},
        {"hand-halves-1-fwd.blob", 1, FIELD(dst.off), 2, "nothing has written"},
        {"hand-halves-1-fwd.blob", 1, FIELD(dst.off), 4, "outside the arrays"},
        {"hand-twout-6-fwd.blob", 0, FIELD(dst.off), 1, "in the staging area"},
        {"hand-halves-1-fwd.blob", 3, FIELD(dst.strides[0]), 0, "a second time in one op"},
        {"hand-halves-1-fwd.blob", 3, FIELD(dst.strides[0]), 2, "outside DST's buffer"},
        {"hand-halves-1-fwd.blob", 3, FIELD(src.target), 3, "outside the buffers of SRC and AUX"},
        {"hand-cmul-1-fwd.blob", 0, FIELD(aux.off), 2, "in no table that it names"},
    };
    for (size_t i = 0; i < sizeof controls / sizeof controls[0]; ++i) {
        uint64_t len = 0;
        uint8_t *blob = read_file(golden, controls[i].file, &len);
        void *arena = NULL;
        const fcp_plan *plan = NULL;
        if (load(blob, len, &arena, &plan) == FCP_OK) {
            uint8_t *ops = (uint8_t *)arena + plan->ops_off;
            memcpy(ops + controls[i].op * sizeof(fcp_op_d) + controls[i].field, &controls[i].value,
                   4);
            execute(plan);
        }
        if (m.violations == 0 || strstr(m.first, controls[i].says) == NULL) {
            printf("control %zu, %s: expected \"%s\", got \"%s\"\n", i, controls[i].file,
                   controls[i].says, m.first);
            ++total.failures;
        }
        free(arena);
        free(blob);
    }
    printf("# %zu controls\n", sizeof controls / sizeof controls[0]);
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--one") == 0) {
        one = 1;
        uint64_t len = 0;
        uint8_t *blob = read_file(argv[2], argv[3], &len);
        check_blob(argv[3], blob, len);
        free(blob);
        return total.failures != 0;
    }
    if (argc < 2 || argv[1][0] == '-') {
        fprintf(stderr, "usage: access_monitor GOLDEN_DIR [DIR...]\n"
                        "       access_monitor --one DIR NAME\n");
        return 2;
    }
    for (int i = 1; i < argc; ++i) {
        if (check_directory(argv[i]) == 0) {
            fprintf(stderr, "access_monitor: no blobs in %s\n", argv[i]);
            return 2;
        }
    }
    check_most_intervals();
    check_controls(argv[1]);
    printf(
        "# %llu blobs loaded, %llu run, %llu element-steps, at most %.1f accesses of fcp_load for "
        "each byte of a blob\n",
        (unsigned long long)total.blobs, (unsigned long long)total.ran,
        (unsigned long long)total.steps, total.most_per_byte);
    printf("%s access monitor: %llu failures\n", total.failures == 0 ? "ok" : "FAIL",
           (unsigned long long)total.failures);
    return total.failures != 0;
}
