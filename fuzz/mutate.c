/* mutate.c: a mutator that knows the plan format, for fuzz/load.c.
 *
 * libFuzzer's own mutations rarely get past the first rules: a byte that is inserted moves every
 * section behind it, and H4 and T2 then reject the blob. This one takes the blob apart by its
 * counts, changes a field, an op, a buffer or a table in place, and writes the offsets, the sizes
 * and the padding again. So most inputs reach the rules about the ops, and many pass them all.
 * One input in eight still gets libFuzzer's mutation, and one in sixteen of the others keeps the
 * offsets as they were.
 *
 * It only ever builds an input. What it makes is checked by fcp_load like any other blob, so a
 * mistake here costs coverage and cannot hide a bug.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

size_t LLVMFuzzerMutate(uint8_t *data, size_t size, size_t max_size);
size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed);

enum {
    HEADER = 64,
    BUFFER = 16,
    TABLE = 24,
    OP = 128,
    SLOT = 32,
    MAX_BUFFERS = 16,
    MAX_TABLES = 64,
    MAX_OPS = 64,        /* the format allows 4096 */
    MAX_ELEMS = 1 << 14, /* the format allows 2^28 */
    MAX_BYTES = 1 << 16  /* of one blob */
};

/* ---- A blob, taken apart ------------------------------------------------------------------ */

typedef struct table {
    uint8_t entry[TABLE];
    uint32_t at; /* its data in plan.data */
    uint32_t bytes;
} table;

typedef struct plan {
    uint8_t header[HEADER];
    uint32_t nb, nt, no;
    uint8_t buffers[MAX_BUFFERS][BUFFER];
    table tables[MAX_TABLES];
    uint8_t ops[MAX_OPS][OP];
    uint8_t data[2 * MAX_BYTES];
    uint32_t used; /* bytes of data */
} plan;

static uint64_t state;

static uint32_t rnd(uint32_t below) /* SplitMix64 */
{
    uint64_t z = (state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return (uint32_t)((z ^ (z >> 31)) % below);
}

static uint32_t get(const uint8_t *p, unsigned width)
{
    uint32_t v = 0;
    for (unsigned i = width; i-- > 0;)
        v = v << 8 | p[i];
    return v;
}

static void put(uint8_t *p, unsigned width, uint32_t v)
{
    for (unsigned i = 0; i < width; ++i, v >>= 8)
        p[i] = (uint8_t)v;
}

static uint32_t table_bytes(const uint8_t *entry)
{
    const uint64_t len = get(entry + 4, 4);
    const uint64_t bytes = entry[0] == 1 ? 16 * len : (4 * len + 7) / 8 * 8;
    return bytes > MAX_BYTES ? MAX_BYTES + 1 : (uint32_t)bytes;
}

/* Takes the blob apart by its counts. 0 if they do not fit it. */
static int take_apart(plan *p, const uint8_t *blob, size_t size)
{
    if (size < HEADER)
        return 0;
    memcpy(p->header, blob, HEADER);
    p->nb = p->header[28];
    p->nt = p->header[29];
    p->no = get(p->header + 30, 2);
    if (p->nb < 2 || p->nb > MAX_BUFFERS || p->nt > MAX_TABLES || p->no < 1 || p->no > MAX_OPS)
        return 0;
    size_t at = HEADER;
    if (size < at + (size_t)p->nb * BUFFER + (size_t)p->nt * TABLE + (size_t)p->no * OP)
        return 0;
    memcpy(p->buffers, blob + at, (size_t)p->nb * BUFFER);
    at += (size_t)p->nb * BUFFER;
    for (uint32_t t = 0; t < p->nt; ++t, at += TABLE)
        memcpy(p->tables[t].entry, blob + at, TABLE);
    memcpy(p->ops, blob + at, (size_t)p->no * OP);
    at += (size_t)p->no * OP;
    p->used = 0;
    for (uint32_t t = 0; t < p->nt; ++t) {
        const uint32_t bytes = table_bytes(p->tables[t].entry);
        if (bytes > size - at || bytes > sizeof p->data - p->used)
            return 0;
        p->tables[t].at = p->used;
        p->tables[t].bytes = bytes;
        memcpy(p->data + p->used, blob + at, bytes);
        p->used += bytes;
        at += bytes;
    }
    return 1;
}

/* Writes the blob, with the counts, and with `layout` the offsets and sizes too. 0 if it does not
 * fit. */
static size_t put_together(const plan *p, uint8_t *out, size_t max_size, int layout)
{
    size_t data = HEADER + (size_t)p->nb * BUFFER + (size_t)p->nt * TABLE + (size_t)p->no * OP;
    size_t total = data;
    for (uint32_t t = 0; t < p->nt; ++t)
        total += p->tables[t].bytes;
    if (total > max_size)
        return 0;
    memcpy(out, p->header, HEADER);
    out[28] = (uint8_t)p->nb;
    out[29] = (uint8_t)p->nt;
    put(out + 30, 2, p->no);
    size_t at = HEADER;
    if (layout) {
        put(out + 8, 4, (uint32_t)total);
        put(out + 12, 4, 0);
        put(out + 32, 4, HEADER);
        put(out + 36, 4, HEADER + p->nb * BUFFER);
        put(out + 40, 4, HEADER + p->nb * BUFFER + p->nt * TABLE);
        put(out + 44, 4, (uint32_t)data);
    }
    memcpy(out + at, p->buffers, (size_t)p->nb * BUFFER);
    at += (size_t)p->nb * BUFFER;
    for (uint32_t t = 0; t < p->nt; ++t, at += TABLE) {
        memcpy(out + at, p->tables[t].entry, TABLE);
        if (layout) {
            put(out + at + 16, 4, (uint32_t)data);
            put(out + at + 20, 4, 0);
        }
        memcpy(out + data, p->data + p->tables[t].at, p->tables[t].bytes);
        data += p->tables[t].bytes;
    }
    memcpy(out + at, p->ops, (size_t)p->no * OP);
    return total;
}

/* ---- The changes -------------------------------------------------------------------------- */

static uint8_t *slot(plan *p, uint32_t op, uint32_t s)
{
    return p->ops[op] + SLOT * (s + 1);
}

/* A value near `old`, or one that the plan uses somewhere, or a limit. */
static uint32_t value(const plan *p, uint32_t old)
{
    const uint32_t n = get(p->header + 16, 4);
    switch (rnd(12)) {
    case 0:
        return old + 1;
    case 1:
        return old - 1;
    case 2:
        return old * 2;
    case 3:
        return old / 2;
    case 4:
        return 0;
    case 5:
        return 1 + rnd(4);
    case 6:
        return n;
    case 7:
        return n + rnd(3) - 1;
    case 8:
        return get(p->ops[rnd(p->no)] + 4 + 4 * rnd(4), 4); /* a count */
    case 9:
        return get(p->ops[rnd(p->no)] + SLOT * (1 + rnd(3)) + 4 * (1 + rnd(6)), 4); /* a slot's */
    case 10:
        return get(p->buffers[rnd(p->nb)] + 4, 4); /* a len */
    default:
        return rnd(16) != 0 ? 1 + rnd(64) : UINT32_C(1) << (26 + rnd(6));
    }
}

static void change_u32(const plan *p, uint8_t *at)
{
    put(at, 4, value(p, get(at, 4)));
}

static void change_slot(plan *p)
{
    uint8_t *s = slot(p, rnd(p->no), rnd(3));
    switch (rnd(8)) {
    case 0:
        s[0] = (uint8_t)rnd(3);
        break;
    case 1:
        s[1] = (uint8_t)rnd(rnd(2) != 0 ? p->nb + 1 : p->nt + 1);
        break;
    case 2:
        s[2] = (uint8_t)rnd(p->nt + 1);
        break;
    case 3:
        change_u32(p, s + 4);
        break;
    case 4:
        change_u32(p, s + 8);
        break;
    case 5:
    case 6:
        change_u32(p, s + 12 + 4 * rnd(4));
        break;
    default:
        memmove(s, slot(p, rnd(p->no), rnd(3)), SLOT);
        break;
    }
}

static void change_op_field(plan *p)
{
    static const uint8_t radix[] = {1, 2, 3, 4, 5, 7, 8, 16, 6, 9, 11, 64, 65};
    uint8_t *o = p->ops[rnd(p->no)];
    switch (rnd(6)) {
    case 0:
        o[0] = (uint8_t)(1 + rnd(6));
        break;
    case 1:
        o[1] = radix[rnd(sizeof radix)];
        break;
    case 2:
        o[2] = (uint8_t)rnd(5);
        break;
    case 3:
        o[3] = (uint8_t)rnd(5);
        break;
    default:
        change_u32(p, o + 4 + 4 * rnd(4));
        break;
    }
}

/* A loop nest that visits the same elements: two loops swapped, or one split in two. */
static void change_loops(plan *p)
{
    uint8_t *o = p->ops[rnd(p->no)];
    const uint32_t nd = o[3];
    if (nd < 1 || nd > 4)
        return;
    if (nd >= 2 && rnd(2) != 0) {
        const uint32_t a = rnd(nd), b = rnd(nd);
        for (uint32_t s = 0; s < 4; ++s) { /* the counts, then the strides of the three slots */
            uint8_t *v = s == 0 ? o + 4 : o + SLOT * s + 12;
            const uint32_t x = get(v + 4 * a, 4), y = get(v + 4 * b, 4);
            put(v + 4 * a, 4, y);
            put(v + 4 * b, 4, x);
        }
        return;
    }
    const uint32_t d = rnd(nd), count = get(o + 4 + 4 * d, 4), by = 2 + rnd(6);
    if (nd == 4 || count % by != 0 || count / by < 2)
        return;
    put(o + 4 + 4 * d, 4, by);
    put(o + 4 + 4 * nd, 4, count / by);
    for (uint32_t s = 1; s < 4; ++s)
        put(o + SLOT * s + 12 + 4 * nd, 4, by * get(o + SLOT * s + 12 + 4 * d, 4));
    o[3] = (uint8_t)(nd + 1);
}

static void change_op_list(plan *p)
{
    const uint32_t a = rnd(p->no), b = rnd(p->no);
    uint8_t t[OP];
    memcpy(t, p->ops[a], OP);
    switch (rnd(4)) {
    case 0: /* swap */
        memmove(p->ops[a], p->ops[b], OP);
        memcpy(p->ops[b], t, OP);
        break;
    case 1:
        memcpy(p->ops[b], t, OP);
        break; /* overwrite */
    case 2:    /* a copy of op a before op b */
        if (p->no < MAX_OPS) {
            memmove(p->ops[b + 1], p->ops[b], (size_t)(p->no - b) * OP);
            memcpy(p->ops[b], t, OP);
            ++p->no;
        }
        break;
    default: /* without op a */
        if (p->no > 1) {
            --p->no;
            memmove(p->ops[a], p->ops[a + 1], (size_t)(p->no - a) * OP);
        }
        break;
    }
}

static void change_buffers(plan *p)
{
    uint8_t *b = p->buffers[rnd(p->nb)];
    uint8_t *work = p->header + 24;
    switch (rnd(6)) {
    case 0:
        change_u32(p, b + 4);
        break;
    case 1:
        change_u32(p, b + 8);
        break;
    case 2:
        change_u32(p, work);
        break;
    case 3: { /* another n, and IN and OUT with it */
        change_u32(p, p->header + 16);
        memcpy(p->buffers[0] + 4, p->header + 16, 4);
        memcpy(p->buffers[1] + 4, p->header + 16, 4);
        break;
    }
    case 4: /* one more SCRATCH, behind the others */
        if (p->nb < MAX_BUFFERS) {
            const uint32_t len = 1 + rnd(2) * value(p, 8) % MAX_ELEMS;
            b = p->buffers[p->nb++];
            memset(b, 0, BUFFER);
            b[0] = 2;
            put(b + 4, 4, len);
            put(b + 8, 4, get(work, 4));
            put(work, 4, get(work, 4) + len);
        }
        break;
    default:
        if (p->nb > 2)
            --p->nb;
        break;
    }
}

static void change_tables(plan *p)
{
    if (p->nt == 0)
        return;
    const uint32_t i = rnd(p->nt);
    table *t = &p->tables[i];
    const uint32_t len = get(t->entry + 4, 4);
    uint8_t *data = p->data + t->at;
    switch (rnd(8)) {
    case 0:
        change_u32(p, t->entry + 8);
        break; /* the bound */
    case 1:
        t->entry[1] ^= 1;
        break; /* PERM */
    case 2:
        t->entry[0] = (uint8_t)(3 - t->entry[0]);
        break; /* the kind; the length follows below */
    case 3:
        change_u32(p, t->entry + 4);
        break;
    case 4: /* a copy of the entry over another one, with its data */
        p->tables[rnd(p->nt)] = *t;
        return;
    case 5: /* two entries of an index table swapped: a permutation stays one */
        if (t->entry[0] == 2 && len > 0 && 4 * (uint64_t)len <= t->bytes) {
            uint8_t *x = data + 4 * rnd(len), *y = data + 4 * rnd(len);
            const uint32_t v = get(x, 4);
            put(x, 4, get(y, 4));
            put(y, 4, v);
        }
        return;
    default:
        if (t->entry[0] == 2 && len > 0 && 4 * (uint64_t)len <= t->bytes)
            change_u32(p, data + 4 * rnd(len));
        else if (t->bytes > 0)
            LLVMFuzzerMutate(data, t->bytes, t->bytes);
        return;
    }
    /* The data has the size that the entry says: cut off, or filled up with zeros at the end. */
    const uint32_t bytes = table_bytes(t->entry);
    if (bytes > t->bytes) {
        if (bytes > sizeof p->data - p->used) {
            put(t->entry + 4, 4, len);
            return;
        }
        memcpy(p->data + p->used, data, t->bytes);
        memset(p->data + p->used + t->bytes, 0, bytes - t->bytes);
        t->at = p->used;
        p->used += bytes;
    }
    t->bytes = bytes;
}

/* What rule O1 calls canonical, so that a change of a kind or of ndims gets past it. */
static void canonical(plan *p)
{
    for (uint32_t k = 0; k < p->no; ++k) {
        uint8_t *o = p->ops[k];
        for (uint32_t d = o[3]; d < 4; ++d)
            put(o + 4 + 4 * d, 4, 1);
        for (uint32_t s = 1; s < 4; ++s) {
            uint8_t *v = o + SLOT * s;
            if (v[0] == 0)
                memset(v, 0, SLOT);
            if (v[0] != 2)
                v[2] = 0;
            if (o[0] != 1)
                put(v + 8, 4, 0);
            for (uint32_t d = o[3]; d < 4; ++d)
                put(v + 12 + 4 * d, 4, 0);
        }
    }
}

size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed)
{
    static plan p;
    state = seed;
    if (rnd(8) == 0 || !take_apart(&p, data, size))
        return LLVMFuzzerMutate(data, size, max_size);
    for (uint32_t k = 1 + rnd(3); k > 0; --k)
        switch (rnd(16)) {
        case 0:
            p.header[20] ^= (uint8_t)(1u << rnd(2));
            break; /* INVERSE, IN_PLACE */
        case 1:
        case 2:
            change_buffers(&p);
            break;
        case 3:
        case 4:
        case 5:
            change_tables(&p);
            break;
        case 6:
        case 7:
            change_op_list(&p);
            break;
        case 8:
        case 9:
            change_loops(&p);
            break;
        case 10:
        case 11:
        case 12:
            change_op_field(&p);
            break;
        default:
            change_slot(&p);
            break;
        }
    if (rnd(8) != 0)
        canonical(&p);
    const size_t made = put_together(&p, data, max_size, rnd(16) != 0);
    return made != 0 ? made : LLVMFuzzerMutate(data, size, max_size);
}
