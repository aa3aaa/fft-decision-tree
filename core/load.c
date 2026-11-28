/* load.c: fcp_load, the plan verifier (docs/format.md section 6), and fcp_arena_size.
 *
 * The blob is copied into the arena once, byte by byte, and every check reads only that copy.
 * The rules run in docs/format.md's order, rule-major: each rule is checked over every entry or
 * op before the next rule starts, and the first failure is returned. tools/fmt_model.py is the
 * executable reading of the same rules; core_tests/test_load.c checks the two agree on every blob
 * of tools/load_corpus.py's corpus: the status, and W(P) for a plan that loads.
 *
 * Every product and sum of plan-controlled values is computed in u64 with
 * __builtin_*_overflow, and an overflow fails the rule that computes it.
 */
#ifndef FCP_CORE_CONFIG_H
#error "core_config.h was not force-included: build the core through core/CMakeLists.txt"
#endif
#include <stddef.h>
#include <stdint.h>

#include "codelets/codelets.h"
#include "fcp/fcp.h"
#include "plan.h"

/* T4 marks a PERM entry by setting bit 31 of its copy. Entries are below len, and a blob of at
 * most FCP_MAX_BLOB_BYTES holds fewer than 2^31 four-byte entries, so the bit is free. */
_Static_assert(FCP_MAX_BLOB_BYTES / 4u <= (UINT64_C(1) << 31), "T4's mark bit must be free");
_Static_assert(sizeof(fcp_op_d) % 8u == 0, "op records keep 8-byte alignment");

enum { LOAD_AUX_NO = 0, LOAD_AUX_TABLE = 1, LOAD_AUX_BUFFER = 2 };

/* What section 3 says one invocation of an op touches. */
typedef struct load_schema {
    uint32_t ok;
    uint32_t e[3]; /* elements per invocation of DST, SRC, AUX */
    uint32_t aux;  /* LOAD_AUX_* */
} load_schema;

/* One interval [lo, hi) of a written set. Sets are kept sorted by (set, lo), with the intervals
 * of one set disjoint and not touching. */
typedef struct load_ivl {
    uint64_t set;
    uint64_t lo;
    uint64_t hi;
} load_ivl;

typedef struct load_layout {
    uint64_t blob_off;
    uint64_t ops_off;
    uint64_t ivl_off;
    uint64_t ivl_cap;
    uint64_t max_ops;
    uint64_t total;
} load_layout;

/* The written sets I1 tracks: one per buffer, and one for OUT as written by ops (F1). */
#define LOAD_SET_OUT_WRITTEN 16u

/* Which word of the op record says its reserved fields were zero (O1 reads it). */
enum { LOAD_RAW_OP = 1u, LOAD_RAW_DST = 2u, LOAD_RAW_SRC = 4u, LOAD_RAW_AUX = 8u };

typedef struct load_ctx {
    struct fcp_plan *pl;
    uint32_t oob; /* a read fell outside the blob copy: a core bug, never a blob property */
} load_ctx;

static uint64_t load_round64(uint64_t x)
{
    return (x + 63u) & ~UINT64_C(63);
}

static load_layout load_layout_for(uint64_t blob_len)
{
    load_layout l;
    uint64_t max_ops = 0;
    if (blob_len >= FCP_HEADER_BYTES) {
        max_ops = (blob_len - FCP_HEADER_BYTES) / FCP_OP_BYTES;
    }
    if (max_ops > FCP_MAX_OPS) {
        max_ops = FCP_MAX_OPS;
    }
    l.max_ops = max_ops;
    /* Each op adds at most one interval to its DST's set and one to OUT's, after the one for IN. */
    l.ivl_cap = 2u * max_ops + 2u;
    l.blob_off = load_round64(sizeof(struct fcp_plan));
    l.ops_off = l.blob_off + load_round64(blob_len);
    l.ivl_off = l.ops_off + load_round64(max_ops * sizeof(fcp_op_d));
    l.total = l.ivl_off + load_round64(l.ivl_cap * sizeof(load_ivl));
    return l;
}

uint64_t fcp_arena_size(uint64_t blob_len)
{
    if (blob_len > FCP_MAX_BLOB_BYTES) {
        return 0;
    }
    return load_layout_for(blob_len).total;
}

/* A little-endian field of the blob copy. */
static uint64_t load_le(load_ctx *c, uint64_t off, uint32_t width)
{
    const struct fcp_plan *pl = c->pl;
    if (off > pl->blob_len || pl->blob_len - off < width) {
        c->oob = 1;
        return 0;
    }
    const uint8_t *b = pl->arena + pl->blob_off + off;
    uint64_t v = 0;
    for (uint32_t k = width; k > 0; --k) {
        v = (v << 8) | b[k - 1u];
    }
    return v;
}

static uint32_t load_u8(load_ctx *c, uint64_t off)
{
    return (uint32_t)load_le(c, off, 1);
}

static uint32_t load_u16(load_ctx *c, uint64_t off)
{
    return (uint32_t)load_le(c, off, 2);
}

static uint32_t load_u32(load_ctx *c, uint64_t off)
{
    return (uint32_t)load_le(c, off, 4);
}

/* 1 if bytes [off, off + len) of the copy are all zero. */
static uint32_t load_zero(load_ctx *c, uint64_t off, uint64_t len)
{
    uint32_t acc = 0;
    for (uint64_t k = 0; k < len; ++k) {
        acc |= load_u8(c, off + k);
    }
    return acc == 0;
}

/* The rules below (O3's max corner, D1's dense tiling, A1's hulls) are written for a codelet
   that touches offsets {0, ..., e-1} of each slot. The generated footprint table must say so for
   every codelet, or the core does not compile. The op_flags twiddle bits are the codelet tw
   values. */
_Static_assert((uint32_t)FCP_DFT_TW_IN == (uint32_t)FCP_TW_IN &&
                   (uint32_t)FCP_DFT_TW_OUT == (uint32_t)FCP_TW_OUT && FCP_TW_NONE == 0,
               "op_flags twiddle bits differ from the codelet tw values");
#define LOAD_FOOTPRINT_DENSE(R, TW, DN, DL, DH, SN, SL, SH, AN, AL, AH)                            \
    _Static_assert((DN) == (R) && (DL) == 0 && (DH) == (DN) - 1 && (SN) == (R) && (SL) == 0 &&     \
                       (SH) == (SN) - 1 &&                                                         \
                       ((TW) == FCP_TW_NONE ? (AN) == 0 && (AL) == 0 && (AH) == 0                  \
                                            : (AN) == (R) && (AL) == 0 && (AH) == (AN) - 1),       \
                   "a codelet footprint is not {0, ..., r-1}");
FCP_CODELET_FOOTPRINTS(LOAD_FOOTPRINT_DENSE)
#undef LOAD_FOOTPRINT_DENSE

static load_schema load_schema_of(uint32_t opcode, uint32_t r, uint32_t f)
{
    load_schema s = {0, {0, 0, 0}, LOAD_AUX_NO};
    switch (opcode) {
    case FCP_OP_DFT:
        if (f == FCP_DFT_GENERIC) {
            if (r >= 2u && r <= 64u) {
                s = (load_schema){1, {r, r, r}, LOAD_AUX_TABLE};
            }
            return s;
        }
        /* A fixed-radix DFT is valid only for a codelet in the generator's footprint table, and
           takes its element counts from it (the table is checked to be dense below). */
        if (f != 0u && f != FCP_DFT_TW_IN && f != FCP_DFT_TW_OUT) {
            return s;
        }
#define LOAD_FOOTPRINT(R, TW, DN, DL, DH, SN, SL, SH, AN, AL, AH)                                  \
    if (r == (R##u) && f == (uint32_t)(TW)) {                                                      \
        s = (load_schema){                                                                         \
            1, {(DN##u), (SN##u), (AN##u)}, (AN) != 0 ? LOAD_AUX_TABLE : LOAD_AUX_NO};             \
    }
        FCP_CODELET_FOOTPRINTS(LOAD_FOOTPRINT)
#undef LOAD_FOOTPRINT
        return s;
    case FCP_OP_CMUL:
        if (f == 0u && r == 1u) {
            s = (load_schema){1, {1, 1, 1}, LOAD_AUX_TABLE};
        }
        return s;
    case FCP_OP_COPY:
        if (f == 0u && r == 1u) {
            s = (load_schema){1, {1, 1, 0}, LOAD_AUX_NO};
        }
        return s;
    case FCP_OP_ZERO:
        if (f == 0u && r == 1u) {
            s = (load_schema){1, {1, 0, 0}, LOAD_AUX_NO};
        }
        return s;
    case FCP_OP_SUM:
        if (f == 0u && r >= 2u && r <= 64u) {
            s = (load_schema){1, {1, r, 0}, LOAD_AUX_NO};
        }
        return s;
    case FCP_OP_ADDB:
        if (f == 0u && r >= 1u && r <= 64u) {
            s = (load_schema){1, {r, r, 1}, LOAD_AUX_BUFFER};
        }
        return s;
    default:
        return s;
    }
}

/* ---- H1..H4 ---------------------------------------------------------------------------- */

static fcp_status load_header(load_ctx *c)
{
    struct fcp_plan *pl = c->pl;
    if (pl->blob_len < FCP_HEADER_BYTES) {
        return FCP_E_H1_HEADER;
    }
    if (load_u8(c, 0) != 'F' || load_u8(c, 1) != 'C' || load_u8(c, 2) != 'P' ||
        load_u8(c, 3) != '1' || load_u16(c, 4) != 1u || load_u16(c, 6) != FCP_HEADER_BYTES) {
        return FCP_E_H1_HEADER;
    }
    uint64_t total = load_le(c, 8, 8);
    uint32_t flags = load_u32(c, 20);
    if (total != pl->blob_len || !load_zero(c, 48, 16) ||
        (flags & ~(uint32_t)(FCP_PLAN_INVERSE | FCP_PLAN_IN_PLACE)) != 0u) {
        return FCP_E_H2_SIZE_FLAGS;
    }
    uint32_t n = load_u32(c, 16);
    uint32_t work = load_u32(c, 24);
    uint32_t nb = load_u8(c, 28);
    uint32_t nt = load_u8(c, 29);
    uint32_t no = load_u16(c, 30);
    if (n < 1u || n > FCP_MAX_N || work > FCP_MAX_N || nb < 2u || nb > FCP_MAX_BUFFERS ||
        nt > FCP_MAX_TABLES || no < 1u || no > FCP_MAX_OPS) {
        return FCP_E_H3_LIMITS;
    }
    uint64_t want = FCP_HEADER_BYTES;
    if (load_u32(c, 32) != want) {
        return FCP_E_H4_OFFSETS;
    }
    want += (uint64_t)FCP_BUFFER_BYTES * nb;
    if (load_u32(c, 36) != want) {
        return FCP_E_H4_OFFSETS;
    }
    want += (uint64_t)FCP_TABLE_BYTES * nt;
    if (load_u32(c, 40) != want) {
        return FCP_E_H4_OFFSETS;
    }
    want += (uint64_t)FCP_OP_BYTES * no;
    uint64_t off_data = load_u32(c, 44);
    if (off_data != want || off_data > total) {
        return FCP_E_H4_OFFSETS;
    }
    pl->n = n;
    pl->flags = flags;
    pl->work_elems = work;
    pl->n_buffers = nb;
    pl->n_tables = nt;
    pl->n_ops = no;
    return c->oob ? FCP_E_INTERNAL : FCP_OK;
}

/* ---- B1, S1, S2 ------------------------------------------------------------------------ */

static fcp_status load_buffers(load_ctx *c)
{
    struct fcp_plan *pl = c->pl;
    for (uint32_t i = 0; i < pl->n_buffers; ++i) {
        uint64_t at = FCP_HEADER_BYTES + (uint64_t)FCP_BUFFER_BYTES * i;
        uint32_t kind = load_u8(c, at);
        uint32_t len = load_u32(c, at + 4);
        uint32_t work_off = load_u32(c, at + 8);
        uint32_t want = i == 0u ? (uint32_t)FCP_BUF_IN
                                : (i == 1u ? (uint32_t)FCP_BUF_OUT : (uint32_t)FCP_BUF_SCRATCH);
        if (kind != want || !load_zero(c, at + 1, 3) || load_u32(c, at + 12) != 0u) {
            return FCP_E_B1_BUFFER;
        }
        if (i <= 1u) {
            if (len != pl->n || work_off != 0u) {
                return FCP_E_B1_BUFFER;
            }
        } else if (len < 1u) {
            return FCP_E_B1_BUFFER;
        }
        pl->buffers[i] = (fcp_buf_d){kind, len, work_off};
    }
    for (uint32_t i = 2; i < pl->n_buffers; ++i) {
        const fcp_buf_d *b = &pl->buffers[i];
        if ((uint64_t)b->work_off + b->len > pl->work_elems) {
            return FCP_E_S1_SCRATCH_RANGE;
        }
    }
    for (uint32_t i = 2; i < pl->n_buffers; ++i) {
        for (uint32_t j = i + 1u; j < pl->n_buffers; ++j) {
            uint64_t ai = pl->buffers[i].work_off;
            uint64_t aj = pl->buffers[j].work_off;
            if (ai < aj + pl->buffers[j].len && aj < ai + pl->buffers[i].len) {
                return FCP_E_S2_SCRATCH_OVERLAP;
            }
        }
    }
    return c->oob ? FCP_E_INTERNAL : FCP_OK;
}

/* ---- T1..T4 ---------------------------------------------------------------------------- */

static uint64_t load_off_tables(const struct fcp_plan *pl)
{
    return FCP_HEADER_BYTES + (uint64_t)FCP_BUFFER_BYTES * pl->n_buffers;
}

static uint64_t load_off_ops(const struct fcp_plan *pl)
{
    return load_off_tables(pl) + (uint64_t)FCP_TABLE_BYTES * pl->n_tables;
}

static uint64_t load_off_data(const struct fcp_plan *pl)
{
    return load_off_ops(pl) + (uint64_t)FCP_OP_BYTES * pl->n_ops;
}

static fcp_status load_tables(load_ctx *c)
{
    struct fcp_plan *pl = c->pl;
    for (uint32_t t = 0; t < pl->n_tables; ++t) {
        uint64_t at = load_off_tables(pl) + (uint64_t)FCP_TABLE_BYTES * t;
        uint32_t kind = load_u8(c, at);
        uint32_t flags = load_u8(c, at + 1);
        uint32_t len = load_u32(c, at + 4);
        uint32_t bound = load_u32(c, at + 8);
        uint64_t data = load_le(c, at + 16, 8);
        if ((kind != FCP_TAB_COMPLEX && kind != FCP_TAB_INDEX_U32) || load_u16(c, at + 2) != 0u ||
            load_u32(c, at + 12) != 0u || len < 1u) {
            return FCP_E_T1_TABLE;
        }
        if (kind == FCP_TAB_COMPLEX) {
            if (flags != 0u || bound != 0u) {
                return FCP_E_T1_TABLE;
            }
        } else {
            if ((flags & ~(uint32_t)FCP_TAB_PERM) != 0u ||
                ((flags & FCP_TAB_PERM) != 0u && bound != len)) {
                return FCP_E_T1_TABLE;
            }
        }
        pl->tables[t] = (fcp_tab_d){kind, flags, len, bound, data};
    }
    uint64_t cursor = load_off_data(pl);
    for (uint32_t t = 0; t < pl->n_tables; ++t) {
        const fcp_tab_d *e = &pl->tables[t];
        if (e->data != cursor) {
            return FCP_E_T2_TABLE_DATA;
        }
        /* len < 2^32, so the size fits; the sum is checked. */
        uint64_t size = (e->kind == FCP_TAB_COMPLEX ? 16u : 4u) * (uint64_t)e->len;
        uint64_t padded = size + ((8u - size % 8u) % 8u);
        uint64_t end = 0;
        if (__builtin_add_overflow(cursor, padded, &end) || end > pl->blob_len) {
            return FCP_E_T2_TABLE_DATA;
        }
        if (!load_zero(c, cursor + size, padded - size)) {
            return FCP_E_T2_TABLE_DATA;
        }
        cursor = end;
    }
    if (cursor != pl->blob_len) {
        return FCP_E_T2_TABLE_DATA;
    }
    for (uint32_t t = 0; t < pl->n_tables; ++t) {
        const fcp_tab_d *e = &pl->tables[t];
        if (e->kind != FCP_TAB_INDEX_U32) {
            continue;
        }
        for (uint64_t k = 0; k < e->len; ++k) {
            if (load_u32(c, e->data + 4u * k) >= e->bound) {
                return FCP_E_T3_INDEX_BOUND;
            }
        }
    }
    if (c->oob) {
        return FCP_E_INTERNAL;
    }
    /* T4. Entries are < len (T3), so the map k -> entry is a permutation iff no entry is hit
     * twice. The copy of entry v carries the mark "v was hit" in its bit 31, which every
     * entry has clear (T3), and the marks are cleared again before the next table. */
    for (uint32_t t = 0; t < pl->n_tables; ++t) {
        const fcp_tab_d *e = &pl->tables[t];
        if (e->kind != FCP_TAB_INDEX_U32 || (e->flags & FCP_TAB_PERM) == 0u) {
            continue;
        }
        uint8_t *base = pl->arena + pl->blob_off + e->data;
        uint32_t ok = 1;
        for (uint64_t k = 0; k < e->len && ok; ++k) {
            uint64_t v = load_u32(c, e->data + 4u * k) & 0x7FFFFFFFu;
            if (v >= e->len || (base[4u * v + 3u] & 0x80u) != 0u) {
                ok = 0;
            } else {
                base[4u * v + 3u] = (uint8_t)(base[4u * v + 3u] | 0x80u);
            }
        }
        for (uint64_t k = 0; k < e->len; ++k) {
            base[4u * k + 3u] = (uint8_t)(base[4u * k + 3u] & 0x7Fu);
        }
        if (!ok) {
            return FCP_E_T4_PERM;
        }
    }
    return c->oob ? FCP_E_INTERNAL : FCP_OK;
}

/* ---- Op decoding ----------------------------------------------------------------------- */

static uint32_t load_slot(load_ctx *c, uint64_t at, fcp_slot_d *s)
{
    s->kind = load_u8(c, at);
    s->target = load_u8(c, at + 1);
    s->index = load_u8(c, at + 2);
    s->off = load_u32(c, at + 4);
    s->inner = load_u32(c, at + 8);
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        s->strides[d] = load_u32(c, at + 12 + (uint64_t)4u * d);
    }
    return load_u8(c, at + 3) == 0u && load_u32(c, at + 28) == 0u;
}

/* Decodes every op record into the arena, and records in raw_ok which of its reserved fields
 * were zero. Nothing here fails: O1 reads what it records. raw_ok shares the interval pool's
 * space, which I1 needs only after O1 is done. */
static void load_decode_ops(load_ctx *c)
{
    struct fcp_plan *pl = c->pl;
    fcp_op_d *ops = (fcp_op_d *)(pl->arena + pl->ops_off);
    uint32_t *raw_ok = (uint32_t *)(pl->arena + pl->ivl_off);
    for (uint32_t k = 0; k < pl->n_ops; ++k) {
        uint64_t at = load_off_ops(pl) + (uint64_t)FCP_OP_BYTES * k;
        fcp_op_d *op = &ops[k];
        op->opcode = load_u8(c, at);
        op->radix = load_u8(c, at + 1);
        op->op_flags = load_u8(c, at + 2);
        op->ndims = load_u8(c, at + 3);
        op->pad = 0;
        for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
            op->counts[d] = load_u32(c, at + 4 + (uint64_t)4u * d);
        }
        uint32_t ok = 0;
        ok |= load_zero(c, at + 20, 12) ? (uint32_t)LOAD_RAW_OP : 0u;
        ok |= load_slot(c, at + 32, &op->dst) ? (uint32_t)LOAD_RAW_DST : 0u;
        ok |= load_slot(c, at + 64, &op->src) ? (uint32_t)LOAD_RAW_SRC : 0u;
        ok |= load_slot(c, at + 96, &op->aux) ? (uint32_t)LOAD_RAW_AUX : 0u;
        raw_ok[k] = ok;
    }
}

static uint32_t load_slot_is_zero(const fcp_slot_d *s)
{
    uint32_t acc = s->kind | s->target | s->index | s->off | s->inner;
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        acc |= s->strides[d];
    }
    return acc == 0u;
}

static uint32_t load_slot_equal(const fcp_slot_d *a, const fcp_slot_d *b)
{
    uint32_t diff = (a->kind ^ b->kind) | (a->target ^ b->target) | (a->index ^ b->index) |
                    (a->off ^ b->off) | (a->inner ^ b->inner);
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        diff |= a->strides[d] ^ b->strides[d];
    }
    return diff == 0u;
}

/* ---- O1..O4 ---------------------------------------------------------------------------- */

static fcp_status load_o1(const fcp_op_d *op, uint32_t raw_ok)
{
    if (op->opcode < FCP_OP_DFT || op->opcode > FCP_OP_ADDB) {
        return FCP_E_O1_OP;
    }
    load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
    if (!sh.ok || op->ndims > FCP_MAX_DIMS || (raw_ok & LOAD_RAW_OP) == 0u) {
        return FCP_E_O1_OP;
    }
    const fcp_slot_d *slots[3] = {&op->dst, &op->src, &op->aux};
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        if (op->counts[d] > FCP_MAX_FIELD) {
            return FCP_E_O1_OP;
        }
    }
    for (uint32_t i = 0; i < 3u; ++i) {
        if (slots[i]->inner > FCP_MAX_FIELD) {
            return FCP_E_O1_OP;
        }
        for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
            if (slots[i]->strides[d] > FCP_MAX_FIELD) {
                return FCP_E_O1_OP;
            }
        }
    }
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        if (d < op->ndims) {
            if (op->counts[d] < 2u) {
                return FCP_E_O1_OP;
            }
        } else if (op->counts[d] != 1u || slots[0]->strides[d] != 0u ||
                   slots[1]->strides[d] != 0u || slots[2]->strides[d] != 0u) {
            return FCP_E_O1_OP;
        }
    }
    for (uint32_t i = 0; i < 3u; ++i) {
        const fcp_slot_d *s = slots[i];
        if ((raw_ok & ((uint32_t)LOAD_RAW_DST << i)) == 0u) { /* DST, SRC, AUX: bits 1, 2, 3 */
            return FCP_E_O1_OP;
        }
        if (s->kind == FCP_SLOT_NONE && !load_slot_is_zero(s)) {
            return FCP_E_O1_OP;
        }
        if (s->kind != FCP_SLOT_INDEXED && s->index != 0u) {
            return FCP_E_O1_OP;
        }
        if (sh.e[i] == 1u && s->inner != 0u) {
            return FCP_E_O1_OP;
        }
    }
    return FCP_OK;
}

static uint32_t load_buffer_slot_ok(const struct fcp_plan *pl, const fcp_slot_d *s)
{
    if (s->kind != FCP_SLOT_AFFINE && s->kind != FCP_SLOT_INDEXED) {
        return 0;
    }
    if (s->target >= pl->n_buffers) {
        return 0;
    }
    if (s->kind == FCP_SLOT_INDEXED) {
        return s->index < pl->n_tables && pl->tables[s->index].kind == FCP_TAB_INDEX_U32;
    }
    return 1;
}

static fcp_status load_o2(const struct fcp_plan *pl, const fcp_op_d *op, load_schema sh)
{
    if (!load_buffer_slot_ok(pl, &op->dst)) {
        return FCP_E_O2_SLOT;
    }
    if (sh.e[1] != 0u) {
        if (!load_buffer_slot_ok(pl, &op->src)) {
            return FCP_E_O2_SLOT;
        }
    } else if (op->src.kind != FCP_SLOT_NONE) {
        return FCP_E_O2_SLOT;
    }
    const fcp_slot_d *a = &op->aux;
    if (sh.aux == LOAD_AUX_NO) {
        return a->kind == FCP_SLOT_NONE ? FCP_OK : FCP_E_O2_SLOT;
    }
    if (a->kind != FCP_SLOT_AFFINE) {
        return FCP_E_O2_SLOT;
    }
    if (sh.aux == LOAD_AUX_TABLE) {
        if (a->target >= pl->n_tables || pl->tables[a->target].kind != FCP_TAB_COMPLEX) {
            return FCP_E_O2_SLOT;
        }
        if ((op->op_flags & FCP_DFT_GENERIC) != 0u) {
            for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
                if (a->strides[d] != 0u) {
                    return FCP_E_O2_SLOT;
                }
            }
        }
        return FCP_OK;
    }
    return a->target < pl->n_buffers ? FCP_OK : FCP_E_O2_SLOT;
}

/* The largest address a slot touches (the max corner), or 0 with *bad set on u64 overflow. */
static uint64_t load_max_corner(const fcp_op_d *op, const fcp_slot_d *s, uint32_t e, uint32_t *bad)
{
    uint64_t hi = s->off;
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        uint64_t term = 0;
        if (__builtin_mul_overflow((uint64_t)op->counts[d] - 1u, (uint64_t)s->strides[d], &term) ||
            __builtin_add_overflow(hi, term, &hi)) {
            *bad = 1;
            return 0;
        }
    }
    uint64_t term = 0;
    if (__builtin_mul_overflow((uint64_t)e - 1u, (uint64_t)s->inner, &term) ||
        __builtin_add_overflow(hi, term, &hi)) {
        *bad = 1;
        return 0;
    }
    return hi;
}

/* The length an AFFINE or INDEXED slot's addresses must stay below (O3). */
static uint64_t load_slot_limit(const struct fcp_plan *pl, const fcp_slot_d *s, uint32_t is_table)
{
    if (s->kind == FCP_SLOT_INDEXED) {
        return pl->tables[s->index].len;
    }
    return is_table ? pl->tables[s->target].len : pl->buffers[s->target].len;
}

/* ---- Hulls and written sets ------------------------------------------------------------ */

typedef struct load_hull {
    uint64_t lo; /* inclusive */
    uint64_t hi; /* inclusive */
} load_hull;

static load_hull load_hull_of(const struct fcp_plan *pl, const fcp_slot_d *s, uint64_t max_corner)
{
    load_hull h;
    if (s->kind == FCP_SLOT_INDEXED) {
        h.lo = 0;
        h.hi = (uint64_t)pl->tables[s->index].bound - 1u;
    } else {
        h.lo = s->off;
        h.hi = max_corner;
    }
    return h;
}

static uint32_t load_overlap(load_hull a, load_hull b)
{
    return !(a.hi < b.lo || b.hi < a.lo);
}

typedef struct load_sets {
    load_ivl *FCP_COUNTED_BY(cap) v;
    uint64_t cap;
    uint64_t count;
} load_sets;

/* Adds [lo, hi) to set s, merging every interval of s that overlaps or touches it. Returns 0 if
 * the pool is full (a core bug: the layout sizes it for every op). */
static uint32_t load_sets_add(load_sets *p, uint64_t s, uint64_t lo, uint64_t hi)
{
    uint64_t w = 0;
    for (uint64_t r = 0; r < p->count; ++r) {
        load_ivl e = p->v[r];
        if (e.set == s && !(e.hi < lo || e.lo > hi)) {
            lo = e.lo < lo ? e.lo : lo;
            hi = e.hi > hi ? e.hi : hi;
        } else {
            p->v[w++] = e;
        }
    }
    p->count = w;
    if (p->count >= p->cap) {
        return 0;
    }
    uint64_t pos = p->count;
    while (pos > 0 &&
           (p->v[pos - 1u].set > s || (p->v[pos - 1u].set == s && p->v[pos - 1u].lo > lo))) {
        p->v[pos] = p->v[pos - 1u];
        --pos;
    }
    p->v[pos] = (load_ivl){s, lo, hi};
    ++p->count;
    return 1;
}

/* 1 if [lo, hi) lies inside one interval of set s. */
static uint32_t load_sets_covers(const load_sets *p, uint64_t s, uint64_t lo, uint64_t hi)
{
    for (uint64_t r = 0; r < p->count; ++r) {
        if (p->v[r].set == s && p->v[r].lo <= lo && hi <= p->v[r].hi) {
            return 1;
        }
    }
    return 0;
}

/* ---- The op rules ---------------------------------------------------------------------- */

/* The later rules recompute what they need instead of keeping per-op state: schemas are cheap,
 * and a max corner recomputed after O3 cannot overflow, since O3 computed it once already. */
static uint64_t load_corner(const fcp_op_d *op, const fcp_slot_d *s, uint32_t e)
{
    uint32_t bad = 0;
    return load_max_corner(op, s, e, &bad);
}

/* D1: the (stride, count) pairs of DST, sorted, must tile [0, extent) densely. Sets *extent. */
static fcp_status load_d1(const fcp_op_d *op, uint32_t e, uint64_t *extent)
{
    uint64_t st[FCP_MAX_DIMS + 1u];
    uint64_t ct[FCP_MAX_DIMS + 1u];
    uint32_t m = 0;
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        if (op->counts[d] > 1u) {
            st[m] = op->dst.strides[d];
            ct[m] = op->counts[d];
            ++m;
        }
    }
    if (e > 1u) {
        st[m] = op->dst.inner;
        ct[m] = e;
        ++m;
    }
    /* Insertion sort by (stride, count). */
    for (uint32_t i = 1; i < m; ++i) {
        uint64_t s = st[i];
        uint64_t k = ct[i];
        uint32_t j = i;
        while (j > 0 && (st[j - 1u] > s || (st[j - 1u] == s && ct[j - 1u] > k))) {
            st[j] = st[j - 1u];
            ct[j] = ct[j - 1u];
            --j;
        }
        st[j] = s;
        ct[j] = k;
    }
    if (m == 0u) {
        *extent = 1;
        return FCP_OK;
    }
    if (st[0] != 1u) {
        return FCP_E_D1_DENSE;
    }
    for (uint32_t i = 1; i < m; ++i) {
        uint64_t want = 0;
        if (st[i] == st[i - 1u] || __builtin_mul_overflow(st[i - 1u], ct[i - 1u], &want) ||
            st[i] != want) {
            return FCP_E_D1_DENSE;
        }
    }
    if (__builtin_mul_overflow(st[m - 1u], ct[m - 1u], extent)) {
        return FCP_E_D1_DENSE;
    }
    return FCP_OK;
}

static fcp_status load_ops(load_ctx *c)
{
    struct fcp_plan *pl = c->pl;
    load_decode_ops(c);
    const fcp_op_d *ops = (const fcp_op_d *)(pl->arena + pl->ops_off);
    const uint32_t *raw_ok = (const uint32_t *)(pl->arena + pl->ivl_off);
    if (c->oob) {
        return FCP_E_INTERNAL;
    }
    const uint32_t no = pl->n_ops;
    for (uint32_t k = 0; k < no; ++k) {
        fcp_status s = load_o1(&ops[k], raw_ok[k]);
        if (s != FCP_OK) {
            return s;
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        load_schema sh = load_schema_of(ops[k].opcode, ops[k].radix, ops[k].op_flags);
        fcp_status s = load_o2(pl, &ops[k], sh);
        if (s != FCP_OK) {
            return s;
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
        const fcp_slot_d *slots[3] = {&op->dst, &op->src, &op->aux};
        for (uint32_t i = 0; i < 3u; ++i) {
            if (slots[i]->kind == FCP_SLOT_NONE) {
                continue;
            }
            uint32_t bad = 0;
            uint64_t hi = load_max_corner(op, slots[i], sh.e[i], &bad);
            uint32_t is_table = i == 2u && sh.aux == LOAD_AUX_TABLE;
            if (bad || hi >= load_slot_limit(pl, slots[i], is_table)) {
                return FCP_E_O3_BOUNDS;
            }
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_slot_d *ds[2] = {&ops[k].dst, &ops[k].src};
        for (uint32_t i = 0; i < 2u; ++i) {
            if (ds[i]->kind == FCP_SLOT_INDEXED &&
                pl->buffers[ds[i]->target].len < pl->tables[ds[i]->index].bound) {
                return FCP_E_O4_INDEX_TARGET;
            }
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        load_schema sh = load_schema_of(ops[k].opcode, ops[k].radix, ops[k].op_flags);
        uint64_t extent = 0;
        fcp_status s = load_d1(&ops[k], sh.e[0], &extent);
        if (s != FCP_OK) {
            return s;
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_slot_d *d = &ops[k].dst;
        if (d->kind != FCP_SLOT_INDEXED) {
            continue;
        }
        load_schema sh = load_schema_of(ops[k].opcode, ops[k].radix, ops[k].op_flags);
        uint64_t extent = 0;
        (void)load_d1(&ops[k], sh.e[0], &extent);
        const fcp_tab_d *t = &pl->tables[d->index];
        if ((t->flags & FCP_TAB_PERM) == 0u || d->off != 0u || extent != t->len) {
            return FCP_E_D2_SCATTER;
        }
    }
    /* D3. With IN_PLACE the shared memory is named buffer 1 only, so buffer ids are memories
     * and A1, A2 and I1 compare ids. */
    const uint32_t in_place = (pl->flags & FCP_PLAN_IN_PLACE) != 0u;
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        if (op->dst.target == FCP_BUF_IN) {
            return FCP_E_D3_DST_TARGET;
        }
        if (in_place) {
            load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
            if ((op->src.kind != FCP_SLOT_NONE && op->src.target == FCP_BUF_IN) ||
                (sh.aux == LOAD_AUX_BUFFER && op->aux.target == FCP_BUF_IN)) {
                return FCP_E_D3_DST_TARGET;
            }
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        if (op->src.kind == FCP_SLOT_NONE || op->dst.target != op->src.target ||
            load_slot_equal(&op->dst, &op->src)) {
            continue;
        }
        load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
        load_hull hd = load_hull_of(pl, &op->dst, load_corner(op, &op->dst, sh.e[0]));
        load_hull hs = load_hull_of(pl, &op->src, load_corner(op, &op->src, sh.e[1]));
        if (load_overlap(hd, hs)) {
            return FCP_E_A1_ALIAS;
        }
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
        if (sh.aux != LOAD_AUX_BUFFER || op->dst.target != op->aux.target) {
            continue;
        }
        load_hull hd = load_hull_of(pl, &op->dst, load_corner(op, &op->dst, sh.e[0]));
        load_hull ha = load_hull_of(pl, &op->aux, load_corner(op, &op->aux, sh.e[2]));
        if (load_overlap(hd, ha)) {
            return FCP_E_A2_AUX_ALIAS;
        }
    }

    /* I1. The caller's input is buffer 0, or buffer 1 with IN_PLACE. */
    load_sets sets = {
        .v = (load_ivl *)(pl->arena + pl->ivl_off), .cap = 2u * (uint64_t)no + 2u, .count = 0};
    if (!load_sets_add(&sets, in_place ? FCP_BUF_OUT : FCP_BUF_IN, 0, pl->n)) {
        return FCP_E_INTERNAL;
    }
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
        const fcp_slot_d *reads[2] = {&op->src, &op->aux};
        const uint32_t read_e[2] = {sh.e[1], sh.e[2]};
        const uint32_t is_read[2] = {op->src.kind != FCP_SLOT_NONE, sh.aux == LOAD_AUX_BUFFER};
        for (uint32_t i = 0; i < 2u; ++i) {
            if (!is_read[i]) {
                continue;
            }
            const fcp_slot_d *s = reads[i];
            load_hull h = load_hull_of(pl, s, load_corner(op, s, read_e[i]));
            if (!load_sets_covers(&sets, s->target, h.lo, h.hi + 1u)) {
                return FCP_E_I1_UNINIT;
            }
        }
        load_hull h = load_hull_of(pl, &op->dst, load_corner(op, &op->dst, sh.e[0]));
        if (!load_sets_add(&sets, op->dst.target, h.lo, h.hi + 1u)) {
            return FCP_E_INTERNAL;
        }
        if (op->dst.target == FCP_BUF_OUT) {
            if (!load_sets_add(&sets, LOAD_SET_OUT_WRITTEN, h.lo, h.hi + 1u)) {
                return FCP_E_INTERNAL;
            }
        }
    }

    /* W1 */
    uint64_t work = 0;
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
        uint64_t inv = 1;
        for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
            if (__builtin_mul_overflow(inv, (uint64_t)op->counts[d], &inv)) {
                return FCP_E_W1_WORK;
            }
        }
        /* Element-steps per invocation (docs/format.md section 5): the larger of the DST and SRC
           element counts, but r^2 for a GENERIC DFT, whose direct sum does r multiply-adds for
           each of its r outputs (exec.c, exec_generic). */
        uint64_t per = sh.e[0] > sh.e[1] ? sh.e[0] : sh.e[1];
        if (op->opcode == FCP_OP_DFT && (op->op_flags & FCP_DFT_GENERIC) != 0u) {
            /* per is r here (r DST and SRC elements), and O1 bounds r by 64. */
            if (__builtin_mul_overflow(per, per, &per)) {
                return FCP_E_W1_WORK;
            }
        }
        uint64_t steps = 0;
        if (__builtin_mul_overflow(inv, per, &steps) ||
            __builtin_add_overflow(work, steps, &work)) {
            return FCP_E_W1_WORK;
        }
    }
    if (work > FCP_MAX_WORK) {
        return FCP_E_W1_WORK;
    }
    /* F1: OUT is fully written by the ops themselves, IN_PLACE or not. */
    if (!load_sets_covers(&sets, LOAD_SET_OUT_WRITTEN, 0, pl->n)) {
        return FCP_E_F1_OUT;
    }
    pl->work = work;
    /* The executor stages a DFT invocation in the work area, past the plan's SCRATCH, when the
     * op is GENERIC or has an INDEXED slot (exec.c). */
    pl->exec_work_elems = pl->work_elems;
    for (uint32_t k = 0; k < no; ++k) {
        const fcp_op_d *op = &ops[k];
        if (op->opcode == FCP_OP_DFT &&
            ((op->op_flags & FCP_DFT_GENERIC) != 0u || op->dst.kind == FCP_SLOT_INDEXED ||
             op->src.kind == FCP_SLOT_INDEXED)) {
            pl->exec_work_elems = pl->work_elems + FCP_STAGE_ELEMS;
        }
    }
    return FCP_OK;
}

fcp_status fcp_load(uint64_t blob_len, const uint8_t *FCP_SIZED_BY(blob_len) blob,
                    uint64_t arena_size, void *FCP_SIZED_BY(arena_size) arena,
                    const fcp_plan **plan)
{
    if (plan == NULL) {
        return FCP_E_NULL;
    }
    *plan = NULL;
    if (blob == NULL || arena == NULL) {
        return FCP_E_NULL;
    }
    if (blob_len > FCP_MAX_BLOB_BYTES) {
        return FCP_E_BLOB_SIZE;
    }
    if ((uintptr_t)arena % FCP_ARENA_ALIGN != 0u) {
        return FCP_E_ARENA_ALIGN;
    }
    const load_layout lay = load_layout_for(blob_len);
    if (arena_size < lay.total) {
        return FCP_E_ARENA_SIZE;
    }
    uint8_t *a = arena;
    struct fcp_plan *pl = (struct fcp_plan *)a;
    *pl = (struct fcp_plan){0};
    pl->arena_size = arena_size;
    pl->arena = a;
    pl->blob_off = lay.blob_off;
    pl->blob_len = blob_len;
    pl->ops_off = lay.ops_off;
    pl->ivl_off = lay.ivl_off;
    pl->max_ops = lay.max_ops;
    /* The one read of the caller's blob. */
    for (uint64_t k = 0; k < blob_len; ++k) {
        a[lay.blob_off + k] = blob[k];
    }
    load_ctx c = {pl, 0};
    fcp_status s = load_header(&c);
    if (s == FCP_OK && pl->n_ops > lay.max_ops) {
        s = FCP_E_INTERNAL;
    }
    if (s == FCP_OK) {
        s = load_buffers(&c);
    }
    if (s == FCP_OK) {
        s = load_tables(&c);
    }
    if (s == FCP_OK) {
        s = load_ops(&c);
    }
    if (s != FCP_OK) {
        pl->tag = 0;
        return s;
    }
    pl->self = pl;
    pl->tag = FCP_PLAN_TAG;
    *plan = pl;
    return FCP_OK;
}

uint32_t fcp_plan_n(const fcp_plan *plan)
{
    return plan->n;
}

uint32_t fcp_plan_flags(const fcp_plan *plan)
{
    return plan->flags;
}

uint32_t fcp_plan_work_elems(const fcp_plan *plan)
{
    return plan->exec_work_elems;
}

uint64_t fcp_plan_work(const fcp_plan *plan)
{
    return plan->work;
}
