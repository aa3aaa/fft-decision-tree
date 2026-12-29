/* field_sweep.c: fcp_load against a list of every element that a plan touches.
 *
 * The other tests ask whether fcp_load names the right rule. This one asks what the rules are for:
 * can a plan that loads do harm? harm() reads the blob on its own (docs/format.md section 2) and
 * goes through the ops invocation by invocation, element by element, with one mark per element of
 * memory. It has no hull, no interval, no sorted strides and no largest address in 64 bits, so it
 * does not share a mistake in one of those with core/load.c or tools/fmt_model.py. A plan that
 * loads must
 *   - keep every address inside its buffer or table, and every SCRATCH element in the work area;
 *   - read only elements that an earlier op wrote, or the caller (I1);
 *   - write each element of a DST once, and no element that the op also reads, unless DST and SRC
 *     are the same slot and the same invocation reads it (A1 and A2: the codelets' pointers are
 *     `restrict`, so an overlap is undefined behaviour even where it changes nothing);
 *   - do W(P) element-steps, and write every element of OUT;
 *   - have no field set that the core ignores.
 * A plan too big to list (MAX_ELEMS, MAX_STEPS) has only its largest addresses, its fields and W(P)
 * checked. The others then run twice, with other values in the memory that no op has written, and
 * OUT must not change. The arrays end where their memory ends, so the ASan build sees an access
 * past one.
 *
 * The plans:
 *   - fields: small plans of one op between COPYs that fill its buffers and one that fills OUT
 *     (build_cell: each opcode, each kind of slot, in place, apart in one buffer, 0 to 4 loops),
 *     and the golden blobs, one op of each shape. Every field of the op, of the buffers and tables
 *     that it names, and of the header gets each of its boundary values (fields_of), and then every
 *     two of these fields at once.
 *   - ops: every plan of three small ops over IN, OUT and one SCRATCH, for I1, F1 and their
 *     intervals.
 *   - slots: every pair of small DST and SRC slots, and of DST and AUX, in one buffer, for O3, D1,
 *     A1 and A2.
 *   - tables: every small index table under a gather and a scatter, for T3, T4, O4 and D2.
 *
 * A control: harm() must also object to plans that fcp_load rejects, for each rule from S1 on that
 * alone stops a harmful plan. A harm() that sees nothing fails there. tools/field_sweep_control.py
 * weakens fcp_load itself, and requires this to notice.
 *
 * Usage: field_sweep GOLDEN_DIR PART OF    runs every OF-th base of each kind, from PART (0 on).
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fcp/fcp.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/asan_interface.h>
#define POISON(p, bytes) ASAN_POISON_MEMORY_REGION(p, bytes)
#define UNPOISON(p, bytes) ASAN_UNPOISON_MEMORY_REGION(p, bytes)
#endif
#endif
#ifndef POISON
#define POISON(p, bytes) ((void)(p), (void)(bytes))
#define UNPOISON(p, bytes) ((void)(p), (void)(bytes))
#endif

enum {
    MAX_BLOB = 1 << 14,
    MAX_ELEMS = 1 << 11, /* of n and of the work area, in a plan that is listed and run */
    MAX_STEPS = 1 << 13, /* W(P) of one */
    STAGE = 128,
    MAX_WRONG = 3
};

static uint64_t get(const uint8_t *p, unsigned width)
{
    uint64_t v = 0;
    while (width-- > 0)
        v = v << 8 | p[width];
    return v;
}

static void put(uint8_t *p, uint64_t v, unsigned width)
{
    for (; width > 0; --width, v >>= 8)
        *p++ = (uint8_t)v;
}

/* ---- What a plan does, from the blob alone ------------------------------------------------ */

enum { DFT = 1, CMUL = 2, COPY = 3, ZERO = 4, ADDB = 6 };
enum { NONE = 0, AFFINE = 1, INDEXED = 2 };
enum { TW_IN = 1, TW_OUT = 2, GENERIC = 4 };
enum { INVERSE = 1, IN_PLACE = 2 };

/* One element of the caller's memory: IN, OUT (with IN_PLACE both are this one) or the work area.
 */
typedef struct mark {
    uint32_t plan;   /* the marks below are of this plan; otherwise nothing has happened here */
    uint8_t written; /* by an op or by the caller */
    uint8_t by_op;   /* by an op */
    uint16_t read;   /* 1 + the last op that read it as SRC */
    uint16_t aux;    /* 1 + the last op that read it as AUX */
    uint16_t wrote;  /* 1 + the last op that wrote it */
    uint32_t reader; /* the invocation that read it as SRC in op `read` */
    uint8_t shared;  /* more than one invocation did */
} mark;

static mark memory[3][MAX_ELEMS];
static uint32_t plan_number;

static struct {
    uint64_t steps;
    uint32_t work_elems; /* with the staging area */
    int listed;          /* 0: too big, and only the largest addresses were checked */
} did;

typedef struct slot {
    const uint8_t *at;
    uint32_t kind, target, index;
    uint64_t off, inner, strides[4];
    uint64_t limit;       /* its addresses are below this */
    const uint8_t *table; /* INDEXED: the entries */
} slot;

static slot slot_at(const uint8_t *at)
{
    slot s = {.at = at, .kind = at[0], .target = at[1], .index = at[2]};
    s.off = get(at + 4, 4);
    s.inner = get(at + 8, 4);
    for (unsigned d = 0; d < 4; ++d)
        s.strides[d] = get(at + 12 + 4 * d, 4);
    return s;
}

static uint64_t address(const slot *s, const uint64_t i[4], uint64_t j)
{
    return s->off + i[0] * s->strides[0] + i[1] * s->strides[1] + i[2] * s->strides[2] +
           i[3] * s->strides[3] + j * s->inner;
}

/* The mark of element q of a slot, or NULL when it is in no memory of the plan. */
static mark *element(const uint8_t *b, const slot *s, uint64_t q)
{
    const uint64_t n = get(b + 16, 4), work = get(b + 24, 4);
    if (s->kind == INDEXED)
        q = get(s->table + 4 * q, 4);
    const uint8_t *e = b + 64 + 16 * (uint64_t)s->target;
    if (q >= get(e + 4, 4))
        return NULL;
    const uint32_t which = s->target >= 2 ? 2 : (b[20] & IN_PLACE) != 0 ? 1 : s->target;
    if (which == 2)
        q += get(e + 8, 4);
    if (q >= (which == 2 ? work : n))
        return NULL;
    mark *m = &memory[which][q];
    if (m->plan != plan_number) {
        memset(m, 0, sizeof *m);
        m->plan = plan_number;
        m->written = which == 0 || (which == 1 && (b[20] & IN_PLACE) != 0);
    }
    return m;
}

static int zero(const uint8_t *p, size_t bytes)
{
    uint8_t acc = 0;
    while (bytes-- > 0)
        acc |= p[bytes];
    return acc == 0;
}

/* Is the slot's target there, and every address of it below its length? Sets limit and table. */
static const char *slot_bounds(const uint8_t *b, slot *s, const uint64_t counts[4], uint64_t e,
                               int is_table)
{
    const uint8_t *tables = b + 64 + 16 * (uint64_t)b[28];
    if (s->kind != AFFINE && (s->kind != INDEXED || is_table))
        return "a slot of the wrong kind";
    if (s->target >= (is_table ? b[29] : b[28]))
        return "a slot of a buffer or table that is not there";
    if (is_table && tables[24 * s->target] != 1)
        return "twiddles that are not in a COMPLEX table";
    s->limit = get(
        (is_table ? tables + 24 * (uint64_t)s->target : b + 64 + 16 * (uint64_t)s->target) + 4, 4);
    if (s->kind == INDEXED) {
        const uint8_t *t = tables + 24 * (uint64_t)s->index;
        if (s->index >= b[29] || t[0] != 2)
            return "an index table that is not there";
        s->limit = get(t + 4, 4);
        s->table = b + get(t + 16, 8);
    }
    unsigned __int128 last = s->off + (unsigned __int128)(e - 1) * s->inner;
    for (unsigned d = 0; d < 4; ++d)
        last += (unsigned __int128)(counts[d] - 1) * s->strides[d];
    return last < s->limit ? NULL : "an address outside its buffer or table";
}

/* Bytes that no rule about memory reads. The format has them zero (section 2, "canonical form"). */
static const char *ignored_fields(const uint8_t *b, uint64_t len)
{
    const uint64_t nb = b[28], nt = b[29], no = get(b + 30, 2);
    const uint64_t tables = 64 + 16 * nb, ops = tables + 24 * nt, data = ops + 128 * no;
    if (memcmp(b, "FCP1\1\0\100\0", 8) != 0 || get(b + 8, 8) != len || get(b + 20, 4) > 3 ||
        !zero(b + 48, 16) || get(b + 32, 4) != 64 || get(b + 36, 4) != tables ||
        get(b + 40, 4) != ops || get(b + 44, 4) != data)
        return "a header that is not the only one for its plan";
    for (uint64_t k = 0; k < nb; ++k) {
        const uint8_t *e = b + 64 + 16 * k;
        if (e[0] != (k < 2 ? k : 2) || !zero(e + 1, 3) || !zero(e + 12, 4) ||
            (k < 2 && (get(e + 8, 4) != 0 || get(e + 4, 4) != get(b + 16, 4))))
            return "a buffer entry with a field that is ignored";
    }
    uint64_t at = data;
    for (uint64_t k = 0; k < nt; ++k) {
        const uint8_t *e = b + tables + 24 * k;
        const uint64_t bytes = (e[0] == 1 ? 16 : 4) * get(e + 4, 4);
        const uint64_t padding = (8 - bytes % 8) % 8;
        if (!zero(e + 2, 2) || !zero(e + 12, 4) || e[1] > (e[0] == 1 ? 0 : 1) ||
            get(e + 16, 8) != at || (e[0] == 1 && get(e + 8, 4) != 0) ||
            bytes + padding > len - at || !zero(b + at + bytes, padding))
            return "a table entry with a field that is ignored, or data out of place";
        at += bytes + padding;
    }
    if (at != len)
        return "bytes behind the last table";
    for (uint64_t k = 0; k < no; ++k) {
        const uint8_t *o = b + ops + 128 * k;
        if (!zero(o + 20, 12))
            return "an op with a reserved byte set";
        for (unsigned i = 0; i < 3; ++i) {
            const uint8_t *s = o + 32 * (i + 1);
            if (s[3] != 0 || !zero(s + 28, 4) || (s[0] == NONE && !zero(s, 32)) ||
                (s[0] != INDEXED && s[2] != 0) || (o[0] != DFT && !zero(s + 8, 4)))
                return "a slot with a field that is ignored";
            for (unsigned d = o[3]; d < 4; ++d)
                if (!zero(s + 12 + 4 * d, 4) || get(o + 4 + 4 * d, 4) != 1)
                    return "a loop past ndims";
        }
    }
    return NULL;
}

/* One op, listed. */
static const char *op_harm(const uint8_t *b, uint64_t k, const uint64_t counts[4], const slot *dst,
                           const slot *src, const slot *aux, uint64_t e)
{
    const uint16_t stamp = (uint16_t)(k + 1);
    const int same_slot = src != NULL && memcmp(dst->at, src->at, 32) == 0;
    uint64_t i[4];
    uint32_t v = 0;
#define EACH_INVOCATION                                                                            \
    for (i[3] = 0, v = 0; i[3] < counts[3]; ++i[3])                                                \
        for (i[2] = 0; i[2] < counts[2]; ++i[2])                                                   \
            for (i[1] = 0; i[1] < counts[1]; ++i[1])                                               \
                for (i[0] = 0; i[0] < counts[0]; ++i[0], ++v)
    if (src != NULL) {
        EACH_INVOCATION
        for (uint64_t j = 0; j < e; ++j) {
            mark *m = element(b, src, address(src, i, j));
            if (m == NULL)
                return "a read outside its buffer";
            if (!m->written)
                return "a read of an element that nothing wrote";
            m->shared = m->read == stamp && (m->shared || m->reader != v);
            m->read = stamp;
            m->reader = v;
        }
    }
    if (aux != NULL) {
        EACH_INVOCATION
        {
            mark *m = element(b, aux, address(aux, i, 0));
            if (m == NULL)
                return "an AUX read outside its buffer";
            if (!m->written)
                return "an AUX read of an element that nothing wrote";
            m->aux = stamp;
        }
    }
    EACH_INVOCATION
    for (uint64_t j = 0; j < e; ++j) {
        mark *m = element(b, dst, address(dst, i, j));
        if (m == NULL)
            return "a write outside its buffer";
        if (m->wrote == stamp)
            return "an element written twice by one op";
        if (m->aux == stamp)
            return "a DST that overlaps AUX";
        if (m->read == stamp && (!same_slot || m->shared || m->reader != v))
            return "a DST that overlaps SRC";
        m->wrote = stamp;
        m->written = m->by_op = 1;
    }
#undef EACH_INVOCATION
    return NULL;
}

/* What is wrong with running this plan, or NULL. The blob's sections must lie inside it (H1 to H4,
 * T2), as they do in any blob that fcp_load accepts or that S1 or a later rule rejects. */
static const char *harm(const uint8_t *b, uint64_t len)
{
    const uint64_t n = get(b + 16, 4), work = get(b + 24, 4), no = get(b + 30, 2);
    const uint8_t *ops = b + get(b + 40, 4);
    ++plan_number;
    did.steps = 0;
    did.work_elems = (uint32_t)work;
    did.listed = n <= MAX_ELEMS && work <= MAX_ELEMS;
    const char *why = ignored_fields(b, len);
    for (uint64_t k = 2; k < b[28] && why == NULL; ++k) {
        const uint8_t *e = b + 64 + 16 * k;
        if (get(e + 4, 4) + get(e + 8, 4) > work)
            why = "a SCRATCH buffer past the work area";
    }
    for (uint64_t k = 0; k < no && why == NULL; ++k) {
        const uint8_t *o = ops + 128 * k;
        const uint32_t opcode = o[0], r = o[1], flags = o[2];
        uint64_t counts[4];
        unsigned __int128 invocations = 1;
        for (unsigned d = 0; d < 4; ++d) {
            counts[d] = get(o + 4 + 4 * d, 4);
            invocations *= counts[d];
            if (counts[d] == 0)
                return "a loop of no iterations";
        }
        const int fixed = r == 2 || r == 3 || r == 4 || r == 5 || r == 7 || r == 8 || r == 16;
        if (opcode == DFT ? !((flags == GENERIC && r >= 2 && r <= 64) || (flags <= TW_OUT && fixed))
                          : (opcode > ADDB || opcode < CMUL || opcode == 5 || flags != 0 || r != 1))
            return "an op that the executor does not have";
        const uint64_t e = opcode == DFT ? r : 1;
        const unsigned __int128 steps = invocations * (flags == GENERIC ? r * r : e);
        slot dst = slot_at(o + 32), src = slot_at(o + 64), aux = slot_at(o + 96);
        const int has_src = opcode != ZERO;
        const int table_aux = opcode == CMUL || (opcode == DFT && flags != 0);
        const int buffer_aux = opcode == ADDB;
        why = slot_bounds(b, &dst, counts, e, 0);
        if (why == NULL && has_src)
            why = slot_bounds(b, &src, counts, e, 0);
        if (why == NULL && (table_aux || buffer_aux))
            why = slot_bounds(b, &aux, counts, e, table_aux);
        if (why == NULL &&
            ((!has_src && src.kind != NONE) || (!table_aux && !buffer_aux && aux.kind != NONE)))
            why = "a slot that the op ignores";
        if (why != NULL)
            return why;
        if (opcode == DFT && (flags == GENERIC || dst.kind == INDEXED || src.kind == INDEXED))
            did.work_elems = (uint32_t)work + STAGE;
        if (steps > (UINT64_C(1) << 34) - did.steps)
            return "more than 2^34 element-steps";
        did.steps += (uint64_t)steps;
        did.listed = did.listed && did.steps <= MAX_STEPS;
        if (did.listed)
            why = op_harm(b, k, counts, &dst, has_src ? &src : NULL, buffer_aux ? &aux : NULL, e);
    }
    for (uint64_t q = 0; q < n && did.listed && why == NULL; ++q) {
        const mark *m = &memory[1][q];
        if (m->plan != plan_number || !m->by_op)
            why = "an element of OUT that no op wrote";
    }
    return why;
}

/* ---- Loading and running ------------------------------------------------------------------- */

static struct {
    uint64_t loaded, accepted, listed, bases, wrong;
    uint64_t rejected[FCP_E_F1_OUT + 1], harmful[FCP_E_F1_OUT + 1];
} total;
static const char *kind = "", *base_name = ""; /* what is being tried, for the messages */
static uint64_t control_every = 1;

static _Alignas(FCP_ARENA_ALIGN) uint8_t arena[8 * MAX_BLOB];
static uint8_t blob_memory[MAX_BLOB];
static double array[6][MAX_ELEMS + STAGE];

/* The last `bytes` of a block, with the rest of it poisoned. */
static void *at_end(void *block, size_t size, size_t bytes)
{
    UNPOISON(block, size);
    POISON(block, size - bytes);
    return (uint8_t *)block + (size - bytes);
}

static void report(const char *what, const uint8_t *b, uint64_t len)
{
    printf("%s, from %s: %s\n  the blob, %llu bytes:", kind, base_name, what,
           (unsigned long long)len);
    for (uint64_t k = 0; k < len; ++k)
        printf("%s%02x", k % 32 == 0 ? "\n  " : "", b[k]);
    printf("\n");
    if (++total.wrong == MAX_WRONG) {
        printf("FAIL field sweep: %d wrong, and it stops here\n", MAX_WRONG);
        exit(1);
    }
}

static void run(const uint8_t *b, uint64_t len, const fcp_plan *plan)
{
    static double first[2][MAX_ELEMS];
    const size_t n = (size_t)get(b + 16, 4), w = did.work_elems;
    const int in_place = (b[20] & IN_PLACE) != 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        double *a[6];
        for (unsigned i = 0; i < 6; ++i) {
            const size_t elems = i < 4 ? n : w;
            const int input = in_place ? i == 2 || i == 3 : i < 2;
            a[i] = at_end(array[i], sizeof array[i], elems * sizeof(double));
            for (size_t q = 0; q < elems; ++q)
                a[i][q] =
                    input ? (double)((q * 5 + i % 2 * 3) % 11) - 4.5 : (pass != 0 ? 1e300 : -7.0);
        }
        if (in_place)
            a[0] = a[2], a[1] = a[3];
        const fcp_status s = fcp_execute(plan, n, a[0], a[1], a[2], a[3], w, a[4], a[5]);
        if (s != FCP_OK) {
            report("it loads and does not run", b, len);
            return;
        }
        if (pass == 0)
            memcpy(first[0], a[2], n * sizeof(double)), memcpy(first[1], a[3], n * sizeof(double));
        else if (memcmp(first[0], a[2], n * sizeof(double)) != 0 ||
                 memcmp(first[1], a[3], n * sizeof(double)) != 0)
            report("OUT depends on memory that no op wrote", b, len);
    }
}

static fcp_status try_blob(const uint8_t *blob, uint64_t len)
{
    const uint64_t asize = fcp_arena_size(len);
    uint8_t *b = at_end(blob_memory, sizeof blob_memory, len);
    memcpy(b, blob, len);
    void *a = at_end(arena, sizeof arena, asize);
    const fcp_plan *plan = NULL;
    const fcp_status s = fcp_load(len, b, asize, a, &plan);
    ++total.loaded;
    if (s > FCP_E_F1_OUT || (s != FCP_OK && s < FCP_E_H1_HEADER)) {
        report("fcp_load returns no rule's status", b, len);
        return s;
    }
    if (s != FCP_OK) {
        ++total.rejected[s];
        /* The control. T1 to T4 reject before anybody has looked at the tables, so harm() cannot.
         */
        if (s >= FCP_E_S1_SCRATCH_RANGE && (s <= FCP_E_S2_SCRATCH_OVERLAP || s >= FCP_E_O1_OP) &&
            total.rejected[s] % control_every == 0 && harm(b, len) != NULL)
            ++total.harmful[s];
        return s;
    }
    ++total.accepted;
    const char *why = harm(b, len);
    if (why == NULL &&
        (fcp_plan_work(plan) != did.steps || fcp_plan_work_elems(plan) != did.work_elems))
        why = "W(P) or the work area is not what the ops use";
    if (why != NULL) {
        report(why, b, len);
    } else if (did.listed) {
        ++total.listed;
        run(b, len, plan);
    }
    return s;
}

/* ---- Plans built by hand -------------------------------------------------------------------- */

typedef struct builder {
    uint8_t b[MAX_BLOB];
    uint32_t nb, nt, no;
    uint8_t buffers[16][16], tables[8][24], ops[8][128];
    uint8_t data[8][2048];
} builder;

static uint32_t add_buffer(builder *p, uint32_t len, uint32_t work_off)
{
    uint8_t *e = p->buffers[p->nb];
    memset(e, 0, 16);
    e[0] = (uint8_t)(p->nb < 2 ? p->nb : 2);
    put(e + 4, len, 4);
    put(e + 8, work_off, 4);
    return p->nb++;
}

static void start(builder *p, uint32_t n, uint32_t flags, uint32_t work)
{
    p->nb = p->nt = p->no = 0;
    memset(p->b, 0, 64);
    memcpy(p->b, "FCP1\1\0\100\0", 8);
    put(p->b + 16, n, 4);
    put(p->b + 20, flags, 4);
    put(p->b + 24, work, 4);
    add_buffer(p, n, 0);
    add_buffer(p, n, 0);
}

static uint32_t add_table(builder *p, uint32_t type, uint32_t flags, uint32_t len, uint32_t bound)
{
    uint8_t *e = p->tables[p->nt];
    memset(e, 0, 24);
    e[0] = (uint8_t)type;
    e[1] = (uint8_t)flags;
    put(e + 4, len, 4);
    put(e + 8, bound, 4);
    memset(p->data[p->nt], 0, sizeof p->data[0]);
    return p->nt++;
}

/* An op with its counts; the slots are still NONE. */
static uint8_t *add_op(builder *p, uint32_t opcode, uint32_t r, uint32_t flags, uint32_t nd,
                       const uint32_t counts[4])
{
    uint8_t *o = p->ops[p->no++];
    memset(o, 0, 128);
    o[0] = (uint8_t)opcode, o[1] = (uint8_t)r, o[2] = (uint8_t)flags, o[3] = (uint8_t)nd;
    for (uint32_t d = 0; d < 4; ++d)
        put(o + 4 + 4 * d, d < nd ? counts[d] : 1, 4);
    return o;
}

static void set_slot(uint8_t *s, uint32_t type, uint32_t target, uint32_t index, uint32_t off,
                     uint32_t inner, uint32_t nd, const uint32_t strides[4])
{
    s[0] = (uint8_t)type, s[1] = (uint8_t)target, s[2] = (uint8_t)index;
    put(s + 4, off, 4);
    put(s + 8, inner, 4);
    for (uint32_t d = 0; d < 4; ++d)
        put(s + 12 + 4 * d, d < nd ? strides[d] : 0, 4);
}

/* COPY of count elements, stride 1. */
static void add_copy(builder *p, uint32_t to, uint32_t to_off, uint32_t from, uint32_t from_off,
                     uint32_t count)
{
    static const uint32_t one[4] = {1, 0, 0, 0};
    const uint32_t nd = count > 1;
    const uint32_t counts[4] = {count, 1, 1, 1};
    uint8_t *o = add_op(p, COPY, 1, 0, nd, counts);
    set_slot(o + 32, AFFINE, to, 0, to_off, 0, nd, one);
    set_slot(o + 64, AFFINE, from, 0, from_off, 0, nd, one);
}

/* The blob, in p->b. */
static uint64_t finish(builder *p)
{
    const uint32_t tables = 64 + 16 * p->nb, ops = tables + 24 * p->nt;
    uint32_t at = ops + 128 * p->no;
    p->b[28] = (uint8_t)p->nb;
    p->b[29] = (uint8_t)p->nt;
    put(p->b + 30, p->no, 2);
    put(p->b + 32, 64, 4);
    put(p->b + 36, tables, 4);
    put(p->b + 40, ops, 4);
    put(p->b + 44, at, 4);
    memcpy(p->b + 64, p->buffers, 16 * (size_t)p->nb);
    memcpy(p->b + ops, p->ops, 128 * (size_t)p->no);
    for (uint32_t t = 0; t < p->nt; ++t) {
        const uint32_t len = (uint32_t)get(p->tables[t] + 4, 4);
        const uint32_t bytes = p->tables[t][0] == 1 ? 16 * len : (4 * len + 7) / 8 * 8;
        put(p->tables[t] + 16, at, 8);
        memcpy(p->b + at, p->data[t], bytes);
        at += bytes;
    }
    memcpy(p->b + tables, p->tables, 24 * (size_t)p->nt);
    put(p->b + 8, at, 8);
    return at;
}

/* ---- fields: every two fields of an op and of what it names --------------------------------- */

enum { MAX_VALUES = 40, MAX_FIELDS = 72 };
typedef struct field {
    uint32_t at, width, n;
    uint32_t also[2]; /* n: IN's and OUT's len move with it. 0 for none */
    uint32_t v[MAX_VALUES];
} field;

static void add_value(field *f, uint64_t old, uint64_t v)
{
    if (v > UINT32_MAX || (f->width == 1 && v > 255) || v == old)
        return;
    for (uint32_t k = 0; k < f->n; ++k)
        if (f->v[k] == v)
            return;
    if (f->n == MAX_VALUES) {
        fprintf(stderr, "field_sweep: MAX_VALUES is too small\n");
        exit(2);
    }
    f->v[f->n++] = (uint32_t)v;
}

static field *add_field(field *fs, uint32_t *nf, uint32_t at, uint32_t width)
{
    if (*nf == MAX_FIELDS) {
        fprintf(stderr, "field_sweep: MAX_FIELDS is too small\n");
        exit(2);
    }
    field *f = &fs[(*nf)++];
    *f = (field){.at = at, .width = width};
    return f;
}

static void add_byte(field *fs, uint32_t *nf, const uint8_t *b, uint32_t at, uint32_t top)
{
    field *f = add_field(fs, nf, at, 1);
    for (uint32_t v = 0; v <= top + 1 && v < 8; ++v)
        add_value(f, b[at], v);
    add_value(f, b[at], 255);
}

/* A u32: its neighbours, the format's caps, and what lets the slot end `slack` elements later,
 * where one more of the field moves its last address by `step`. */
static field *add_word(field *fs, uint32_t *nf, const uint8_t *b, uint32_t at, uint64_t slack,
                       uint64_t step)
{
    const uint64_t v = get(b + at, 4), n = get(b + 16, 4);
    field *f = add_field(fs, nf, at, 4);
    if (step != 0) {
        add_value(f, v, v + slack / step);
        add_value(f, v, v + slack / step + 1);
        if ((step & (step - 1)) == 0) /* the same last address in 32 bits */
            add_value(f, v, v + (UINT64_C(1) << 32) / step);
    }
    add_value(f, v, v + 1);
    add_value(f, v, v - 1);
    add_value(f, v, 0);
    add_value(f, v, 1);
    add_value(f, v, 2);
    add_value(f, v, 3);
    add_value(f, v, 2 * v);
    add_value(f, v, v / 2);
    add_value(f, v, n);
    add_value(f, v, n - 1);
    add_value(f, v, n + 1);
    add_value(f, v, 17); /* 16 * 2^28 is 0 in 32 bits */
    add_value(f, v, (1u << 28) - 1);
    add_value(f, v, 1u << 28);
    add_value(f, v, (1u << 28) + 1);
    add_value(f, v, 1u << 31);
    add_value(f, v, UINT32_MAX);
    add_value(f, v, (UINT64_C(1) << 32) - v); /* a stride back to 0, in 32 bits */
    return f;
}

/* The fields that belong to op k: its own, the header's, and those of the entries that it names. */
static uint32_t fields_of(field *fs, const uint8_t *b, uint64_t k)
{
    const uint32_t tables = (uint32_t)get(b + 36, 4);
    const uint32_t o = (uint32_t)get(b + 40, 4) + 128 * (uint32_t)k;
    const uint32_t nb = b[28], nt = b[29];
    uint32_t nf = 0;
    uint8_t seen[2][256] = {{0}};
    field *f = add_field(fs, &nf, o, 1);
    for (uint32_t v = 0; v <= 7; ++v)
        add_value(f, b[o], v);
    f = add_field(fs, &nf, o + 1, 1);
    static const uint8_t radices[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 17, 64, 65, 255};
    for (size_t i = 0; i < sizeof radices; ++i)
        add_value(f, b[o + 1], radices[i]);
    add_byte(fs, &nf, b, o + 2, 7);
    add_byte(fs, &nf, b, o + 3, 4);
    const uint64_t e = b[o] == DFT ? b[o + 1] : 1;
    for (uint32_t d = 0; d < 4; ++d)
        add_word(fs, &nf, b, o + 4 + 4 * d, 0, 0);
    for (uint32_t i = 1; i <= 3; ++i) {
        const uint32_t at = o + 32 * i;
        const slot s = slot_at(b + at);
        const int is_table = i == 3 && b[o] != ADDB;
        if (s.kind == NONE) {
            add_byte(fs, &nf, b, at, 2);
            add_byte(fs, &nf, b, at + 1, 1);
            continue;
        }
        const uint32_t entry = is_table ? tables + 24 * s.target : 64 + 16 * s.target;
        uint64_t last = s.off + (e - 1) * s.inner;
        for (uint32_t d = 0; d < 4; ++d)
            last += (get(b + o + 4 + 4 * d, 4) - 1) * s.strides[d];
        const uint64_t limit = get(b + (s.kind == INDEXED ? tables + 24 * s.index : entry) + 4, 4);
        const uint64_t slack = limit - 1 - last;
        add_byte(fs, &nf, b, at, 2);
        add_byte(fs, &nf, b, at + 1, is_table ? nt : nb);
        add_byte(fs, &nf, b, at + 2, nt);
        add_byte(fs, &nf, b, at + 3, 0);
        f = add_word(fs, &nf, b, at + 4, slack, 1);
        for (uint64_t v = 4; v <= 12;
             ++v) /* the hole that build_cell leaves, and the other slot's ends */
            add_value(f, s.off, v);
        add_word(fs, &nf, b, at + 8, slack, e - 1);
        for (uint32_t d = 0; d < 4; ++d)
            add_word(fs, &nf, b, at + 12 + 4 * d, slack, get(b + o + 4 + 4 * d, 4) - 1);
        if (!is_table && s.target >= 2 && !seen[0][s.target]++) {
            add_word(fs, &nf, b, entry + 4, 0, 0);
            add_word(fs, &nf, b, entry + 8, 0, 0);
        }
        const uint32_t t = is_table ? s.target : s.kind == INDEXED ? s.index : 256;
        if (t < 256 && !seen[1][t]++) {
            const uint32_t entries = (uint32_t)get(b + tables + 24 * t + 16, 8);
            add_byte(fs, &nf, b, tables + 24 * t, 2);
            add_byte(fs, &nf, b, tables + 24 * t + 1, 1);
            add_word(fs, &nf, b, tables + 24 * t + 4, 0, b[tables + 24 * t] == 1 ? 16 : 4);
            add_word(fs, &nf, b, tables + 24 * t + 8, 0, 0);
            if (!is_table) {
                add_word(fs, &nf, b, entries, 0, 0);
                add_word(fs, &nf, b, entries + 4 * (uint32_t)(limit - 1), 0, 0);
            }
        }
    }
    add_byte(fs, &nf, b, 20, 3);
    add_word(fs, &nf, b, 24, 0, 0);
    f = add_word(fs, &nf, b, 16, 0, 0);
    f->also[0] = 64 + 4;
    f->also[1] = 80 + 4;
    return nf;
}

static void set_field(uint8_t *b, const field *f, uint64_t v)
{
    put(b + f->at, v, f->width);
    for (unsigned k = 0; k < 2; ++k)
        if (f->also[k] != 0)
            put(b + f->also[k], v, 4);
}

static void sweep_op(uint8_t *b, uint64_t len, uint64_t k)
{
    static field fs[MAX_FIELDS];
    const uint32_t nf = fields_of(fs, b, k);
    ++total.bases;
    for (uint32_t i = 0; i < nf; ++i) {
        const uint64_t old_i = get(b + fs[i].at, fs[i].width);
        for (uint32_t x = 0; x < fs[i].n; ++x) {
            set_field(b, &fs[i], fs[i].v[x]);
            try_blob(b, len);
            for (uint32_t j = i + 1; j < nf; ++j) {
                const uint64_t old_j = get(b + fs[j].at, fs[j].width);
                for (uint32_t y = 0; y < fs[j].n; ++y) {
                    set_field(b, &fs[j], fs[j].v[y]);
                    try_blob(b, len);
                }
                set_field(b, &fs[j], old_j);
            }
        }
        set_field(b, &fs[i], old_i);
    }
}

/* One op between a prologue and an epilogue. SCRATCH A has E elements, a hole of one that nothing
 * writes, E more and one more; SCRATCH B has E. E is the elements of the op's DST. */
enum { ARRANGE_OTHER, ARRANGE_SAME, ARRANGE_APART, ARRANGE_IN_OUT, ARRANGEMENTS };
typedef struct cell {
    uint32_t opcode, r, flags;
    uint32_t nd, counts[4];
    uint32_t arrangement, dst_kind, src_kind, plan_flags, inner_first;
} cell;

static uint64_t build_cell(builder *p, const cell *c)
{
    const uint32_t e = c->opcode == DFT ? c->r : 1;
    uint32_t inv = 1, strides[4] = {0}, all = e;
    for (uint32_t d = 0; d < c->nd; ++d)
        all *= c->counts[d];
    uint32_t inner = e > 1 && c->inner_first ? 1 : 0;
    inv = c->inner_first ? e : 1;
    for (uint32_t d = 0; d < c->nd; ++d) {
        strides[d] = inv;
        inv *= c->counts[d];
    }
    if (e > 1 && !c->inner_first)
        inner = inv;
    const uint32_t in = (c->plan_flags & IN_PLACE) != 0 ? 1 : 0;
    start(p, all, c->plan_flags, 3 * all + 6);
    const uint32_t a = add_buffer(p, 2 * all + 2, 1);
    add_buffer(p, 1, 0); /* between A and B in number, so that A and B are not neighbours */
    const uint32_t b = add_buffer(p, all, 2 * all + 4);
    const uint32_t roots = add_table(p, 1, 0, 2 * e + 6, 0);
    for (uint32_t k = 0; k < 4 * e + 12; ++k) {
        const double x = 0.5 + 0.25 * (double)(k % 5);
        memcpy(p->data[roots] + 8 * (size_t)k, &x, 8);
    }
    const uint32_t perm = add_table(p, 2, 1, all, all), gather = add_table(p, 2, 0, all, all);
    for (uint32_t k = 0; k < all; ++k) {
        put(p->data[perm] + 4 * (size_t)k, all - 1 - k, 4);
        put(p->data[gather] + 4 * (size_t)k, (k * k + all - 1) % all, 4);
    }
    add_copy(p, a, 0, in, 0, all);
    add_copy(p, a, all + 1, in, 0, all);
    add_copy(p, b, 0, in, 0, all);
    uint8_t *o = add_op(p, c->opcode, c->r, c->flags, c->nd, c->counts);
    uint32_t from = a, to = b, from_off = 0, index = gather;
    if (c->arrangement == ARRANGE_SAME)
        to = a, index = perm;
    else if (c->arrangement == ARRANGE_APART)
        to = a, from_off = all + 1;
    else if (c->arrangement == ARRANGE_IN_OUT)
        to = 1, from = in == 1 ? a : 0;
    set_slot(o + 32, c->dst_kind, to, c->dst_kind == INDEXED ? perm : 0, 0, inner, c->nd, strides);
    if (c->opcode != ZERO)
        set_slot(o + 64, c->src_kind, from, c->src_kind == INDEXED ? index : 0, from_off, inner,
                 c->nd, strides);
    if (c->opcode == CMUL || c->flags != 0)
        set_slot(o + 96, AFFINE, roots, 0, 1, e > 1 ? 1 : 0, 0, strides);
    if (c->opcode == ADDB && c->arrangement == ARRANGE_APART) {
        /* AUX apart from DST in one buffer, and SRC out of the way, or A1 would answer for A2. */
        set_slot(o + 64, AFFINE, b, 0, 0, 0, c->nd, strides);
        set_slot(o + 96, AFFINE, a, 0, from_off, 0, c->nd, strides);
    } else if (c->opcode == ADDB) { /* one element of the other SCRATCH, again and again */
        const uint32_t none[4] = {0};
        set_slot(o + 96, AFFINE, to == a ? b : a, 0, 0, 0, c->nd, none);
    }
    if (to != 1)
        add_copy(p, 1, 0, to, 0, all);
    return finish(p);
}

static const struct {
    uint32_t opcode, r, flags;
} kinds[] = {{COPY, 1, 0},    {ZERO, 1, 0},     {CMUL, 1, 0},      {ADDB, 1, 0},      {DFT, 2, 0},
             {DFT, 3, TW_IN}, {DFT, 2, TW_OUT}, {DFT, 3, GENERIC}, {DFT, 33, GENERIC}};

static uint64_t part, parts;

static void sweep_cells(void)
{
    static builder p;
    static const uint32_t loops[][5] = {{0, 1, 1, 1, 1}, {1, 3, 1, 1, 1}, {1, 33, 1, 1, 1},
                                        {2, 2, 3, 1, 1}, {3, 2, 2, 2, 1}, {4, 2, 2, 2, 2}};
    uint64_t number = 0;
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; ++k)
        for (size_t l = 0; l < sizeof loops / sizeof loops[0]; ++l)
            for (uint32_t x = 0; x < ARRANGEMENTS * 16; ++x) {
                cell c = {.opcode = kinds[k].opcode, .r = kinds[k].r, .flags = kinds[k].flags};
                c.nd = loops[l][0];
                memcpy(c.counts, loops[l] + 1, sizeof c.counts);
                c.arrangement = x % ARRANGEMENTS;
                c.dst_kind = (x / ARRANGEMENTS & 1) != 0 ? INDEXED : AFFINE;
                c.src_kind = (x / ARRANGEMENTS & 2) != 0 ? INDEXED : AFFINE;
                c.plan_flags = (x / ARRANGEMENTS & 4) != 0 ? IN_PLACE : INVERSE;
                c.inner_first = x / ARRANGEMENTS / 8;
                const int same = c.arrangement == ARRANGE_SAME;
                if ((c.inner_first && (c.r == 1 || c.nd == 0)) || (c.r == 33 && c.nd != 0) ||
                    (c.nd == 1 && c.counts[0] == 33 && c.opcode == DFT && c.r != 2) ||
                    (c.opcode == ZERO && (same || c.src_kind == INDEXED)) ||
                    (same && c.dst_kind != c.src_kind) ||
                    /* an INDEXED slot reads or writes its buffer from 0 on */
                    (c.arrangement == ARRANGE_APART && c.opcode != ZERO &&
                     (c.dst_kind == INDEXED || c.src_kind == INDEXED)))
                    continue;
                if (number++ % parts != part)
                    continue;
                char name[96];
                snprintf(name, sizeof name, "cell %llu (opcode %u, r %u)",
                         (unsigned long long)number - 1, c.opcode, c.r);
                base_name = name;
                const uint64_t len = build_cell(&p, &c);
                if (try_blob(p.b, len) != FCP_OK)
                    report("a cell does not load", p.b, len);
                sweep_op(p.b, len, 3);
            }
}

/* What makes two ops alike, for the golden blobs: a hundred plans have a few dozen kinds of op. */
static uint64_t signature(const uint8_t *b, const uint8_t *o)
{
    uint64_t s = b[20] & IN_PLACE;
    s = s * 8 + o[0];
    s = s * 256 + o[1];
    s = s * 8 + o[2];
    s = s * 8 + o[3];
    for (unsigned i = 1; i <= 3; ++i)
        s = s * 4 + o[32 * i];
    s = s * 2 + (memcmp(o + 32, o + 64, 32) == 0);
    return s * 2 + (o[33] == o[65]);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void sweep_golden(const char *dir)
{
    static char names[512][64];
    static char *sorted[512];
    static uint8_t b[MAX_BLOB + 1];
    static uint64_t seen[4096];
    size_t n_names = 0, n_seen = 0;
    DIR *d = opendir(dir);
    if (d == NULL) {
        fprintf(stderr, "field_sweep: cannot open %s\n", dir);
        exit(2);
    }
    for (const struct dirent *e; (e = readdir(d)) != NULL;) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot != NULL && strcmp(dot, ".blob") == 0 && strlen(e->d_name) < 64 && n_names < 512) {
            strcpy(names[n_names], e->d_name);
            sorted[n_names] = names[n_names];
            ++n_names;
        }
    }
    closedir(d);
    qsort(sorted, n_names, sizeof sorted[0], by_name);
    uint64_t number = 0;
    for (size_t i = 0; i < n_names; ++i) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, sorted[i]);
        FILE *f = fopen(path, "rb");
        if (f == NULL)
            exit(2);
        const uint64_t len = fread(b, 1, sizeof b, f);
        fclose(f);
        base_name = sorted[i];
        if (len > MAX_BLOB || try_blob(b, len) != FCP_OK || !did.listed)
            continue;
        const uint64_t ops = get(b + 40, 4);
        for (uint64_t k = 0; k < get(b + 30, 2) && n_seen < 4096; ++k) {
            const uint64_t s = signature(b, b + ops + 128 * k);
            size_t at = 0;
            while (at < n_seen && seen[at] != s)
                ++at;
            if (at < n_seen)
                continue;
            seen[n_seen++] = s;
            if (number++ % parts == part)
                sweep_op(b, len, k);
        }
    }
}

/* ---- ops, slots, tables: everything small --------------------------------------------------- */

/* Three ops, each a ZERO, a COPY (SRC stride 0 or 1) or an ADDB of an element to itself, over IN,
 * OUT and one SCRATCH of 3 elements. */
static void sweep_ops(void)
{
    enum { N = 3 };
    static builder p;
    static uint8_t list[512][128];
    uint32_t n_list = 0;
    kind = "ops", base_name = "three small ops";
    for (uint32_t opcode = 0; opcode < 3; ++opcode)
        for (uint32_t to = 1; to <= 2; ++to)
            for (uint32_t lo = 0; lo < N; ++lo)
                for (uint32_t count = 1; count <= N - lo; ++count)
                    for (uint32_t from = 0; from < (opcode != 0 ? 3 : 1); ++from)
                        for (uint32_t off = 0; off < (opcode != 0 ? N : 1); ++off)
                            for (uint32_t st = 0; st < (opcode == 1 && count > 1 ? 2 : 1); ++st) {
                                if (opcode == 2 && count != 1)
                                    continue;
                                const uint32_t one[4] = {1, 0, 0, 0}, by[4] = {st, 0, 0, 0};
                                const uint32_t counts[4] = {count, 1, 1, 1}, nd = count > 1;
                                static const uint32_t codes[] = {ZERO, COPY, ADDB};
                                p.no = 0;
                                uint8_t *o = add_op(&p, codes[opcode], 1, 0, nd, counts);
                                set_slot(o + 32, AFFINE, to, 0, lo, 0, nd, one);
                                if (opcode != 0)
                                    set_slot(o + 64, AFFINE, from, 0, off, 0, nd, by);
                                if (opcode == 2)
                                    set_slot(o + 96, AFFINE, from, 0, off, 0, 0, by);
                                memcpy(list[n_list++], o, 128);
                            }
    for (uint32_t flags = 0; flags <= IN_PLACE; flags += IN_PLACE) {
        start(&p, N, flags, N);
        add_buffer(&p, N, 0);
        for (uint32_t x = (uint32_t)part; x < n_list; x += (uint32_t)parts)
            for (uint32_t y = 0; y < n_list; ++y) {
                memcpy(p.ops[0], list[x], 128);
                memcpy(p.ops[1], list[y], 128);
                p.no = 3;
                const uint64_t len = finish(&p);
                for (uint32_t z = 0; z < n_list; ++z) {
                    memcpy(p.b + len - 128, list[z], 128);
                    try_blob(p.b, len);
                }
            }
        ++total.bases;
    }
}

/* DST and SRC, or DST and AUX, in one SCRATCH of 9 elements that is written before. */
static void sweep_slots(void)
{
    enum { LEN = 9, SLOTS = 4 * 4 * 4 * 5 };
    static builder p;
    static const uint32_t strides[] = {0, 1, 2, 3}, offs[] = {0, 1, 2, 4, 5};
    static const uint32_t loops[][3] = {{0, 1, 1}, {1, 2, 1}, {1, 3, 1}, {2, 2, 2}};
    kind = "slots", base_name = "two small slots";
    for (uint32_t what = 0; what < 3; ++what) /* COPY, a DFT of 2, ADDB */
        for (uint32_t l = 0; l < 4; ++l) {
            const uint32_t nd = loops[l][0], counts[4] = {loops[l][1], loops[l][2], 1, 1};
            start(&p, LEN, 0, LEN);
            add_buffer(&p, LEN, 0);
            add_copy(&p, 2, 0, 0, 0, LEN);
            uint8_t *o = add_op(&p,
                                what == 0   ? COPY
                                : what == 1 ? DFT
                                            : ADDB,
                                what == 1 ? 2 : 1, 0, nd, counts);
            for (uint32_t i = 1; i <= 2; ++i)
                set_slot(o + 32 * i, AFFINE, 2, 0, 0, 0, 0, strides);
            if (what == 2)
                set_slot(o + 64, AFFINE, 0, 0, 0, 0, 0, strides),
                    set_slot(o + 96, AFFINE, 2, 0, 0, 0, 0, strides);
            add_copy(&p, 1, 0, 2, 0, LEN);
            const uint64_t len = finish(&p);
            uint8_t *at = p.b + get(p.b + 40, 4) + 128;
            ++total.bases;
            for (uint32_t x = (uint32_t)part; x < SLOTS * SLOTS; x += (uint32_t)parts) {
                const uint32_t which[2] = {x / SLOTS, x % SLOTS};
                uint32_t skip = 0;
                for (uint32_t i = 0; i < 2; ++i) {
                    uint8_t *s = at + 32 * (i == 0 ? 1 : what == 2 ? 3 : 2);
                    const uint32_t v = which[i], s0 = strides[v % 4], s1 = strides[v / 4 % 4],
                                   in = strides[v / 16 % 4];
                    skip |= (nd < 1 && s0 != 0) || (nd < 2 && s1 != 0) || (what != 1 && in != 0);
                    put(s + 4, offs[v / 64], 4);
                    put(s + 8, in, 4);
                    put(s + 12, s0, 4);
                    put(s + 16, s1, 4);
                }
                if (!skip)
                    try_blob(p.b, len);
            }
        }
}

/* An index table of 1 to 4 entries below 5, with every bound to 5 and with and without PERM, that a
 * COPY gathers or scatters through, on buffers of 3 and 4 elements. */
static void sweep_tables(void)
{
    static builder p;
    kind = "tables", base_name = "a small index table";
    uint64_t number = 0;
    for (uint32_t scatter = 0; scatter < 2; ++scatter)
        for (uint32_t tlen = 1; tlen <= 4; ++tlen)
            for (uint32_t count = 1; count <= 4; ++count)
                for (uint32_t blen = 3; blen <= 4; ++blen)
                    for (uint32_t bound = 0; bound <= 5; ++bound)
                        for (uint32_t perm = 0; perm < 2; ++perm) {
                            if (number++ % parts != part)
                                continue;
                            const uint32_t one[4] = {1, 0, 0, 0}, counts[4] = {count, 1, 1, 1};
                            start(&p, 4, 0, blen);
                            add_buffer(&p, blen, 0);
                            add_table(&p, 2, perm, tlen, bound);
                            add_copy(&p, 1, 0, 0, 0, 4);
                            add_copy(&p, 2, 0, 0, 0, scatter ? 1 : blen);
                            uint8_t *o = add_op(&p, COPY, 1, 0, count > 1, counts);
                            set_slot(o + 32, scatter ? INDEXED : AFFINE, scatter ? 2 : 1, 0, 0, 0,
                                     count > 1, one);
                            set_slot(o + 64, scatter ? AFFINE : INDEXED, scatter ? 0 : 2, 0, 0, 0,
                                     count > 1, one);
                            if (scatter)
                                add_copy(&p, 1, 0, 2, 0, count);
                            const uint64_t len = finish(&p);
                            const uint64_t entries = get(p.b + 44, 4);
                            uint32_t most = 1;
                            for (uint32_t k = 0; k < tlen; ++k)
                                most *= 5;
                            ++total.bases;
                            for (uint32_t x = 0; x < most; ++x) {
                                for (uint32_t k = 0, rest = x; k < tlen; ++k, rest /= 5)
                                    put(p.b + entries + 4 * (uint64_t)k, rest % 5, 4);
                                try_blob(p.b, len);
                            }
                        }
}

/* --------------------------------------------------------------------------------------------- */

int main(int argc, char **argv)
{
    parts = argc == 4 ? strtoull(argv[3], NULL, 10) : 0;
    part = argc == 4 ? strtoull(argv[2], NULL, 10) : 0;
    if (parts == 0 || part >= parts) {
        fprintf(stderr, "usage: field_sweep GOLDEN_DIR PART OF\n");
        return 2;
    }
    sweep_ops();
    sweep_slots();
    sweep_tables();
    control_every = 64; /* the plans above are the ones that show harm() at work */
    kind = "fields";
    sweep_cells();
    sweep_golden(argv[1]);
    uint64_t unseen = 0;
    for (fcp_status s = FCP_E_H1_HEADER; s <= FCP_E_F1_OUT; ++s) {
        printf("# %-24s %12llu rejected, %10llu of them harmful\n", fcp_status_name(s),
               (unsigned long long)total.rejected[s], (unsigned long long)total.harmful[s]);
        /* A2, D2, O4 and D3 stop plans that another rule or the caller's arrays make harmless. */
        if (total.harmful[s] == 0 &&
            (s == FCP_E_S1_SCRATCH_RANGE || s == FCP_E_O1_OP || s == FCP_E_O2_SLOT ||
             s == FCP_E_O3_BOUNDS || s == FCP_E_D1_DENSE || s == FCP_E_A1_ALIAS ||
             s == FCP_E_A2_AUX_ALIAS || s == FCP_E_I1_UNINIT || s == FCP_E_F1_OUT)) {
            printf("control: harm() objects to no plan that %s stops\n", fcp_status_name(s));
            ++unseen;
        }
    }
    printf("# %llu bases, %llu plans, %llu loaded, %llu of them listed and run\n",
           (unsigned long long)total.bases, (unsigned long long)total.loaded,
           (unsigned long long)total.accepted, (unsigned long long)total.listed);
    printf("%s field sweep: %llu wrong\n", total.wrong + unseen == 0 ? "ok" : "FAIL",
           (unsigned long long)total.wrong);
    return total.wrong + unseen != 0;
}
