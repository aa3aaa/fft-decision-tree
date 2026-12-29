/* exec_harness.c: CBMC's proof that fcp_execute stays inside its arrays, for every op that the
 * loader's checks accept and at every size the format allows, and that fcp_load stays inside the
 * blob, the arena, its own variables and *plan, for a blob of any length. tools/cbmc_exec.py runs
 * it.
 *
 * It is proven in parts (FCP_CBMC_PART), as no solver takes a full-width product and the memory in
 * one go. Each part runs real functions of core/load.c and core/exec.c, which this file includes.
 * Where a part replaces a function by one of the stand-ins below (prove_...), the stand-in asserts
 * what the function needs and gives back any value that meets what another part proves about it.
 * assumptions.txt has a row for each thing that a part takes for granted, with what proves it, and
 * the tool checks that each is there:
 *
 *   READ     load_le and load_zero, by which the loader reads the blob: they stay in its copy, and
 *            write nothing but the context's mark.
 *   PRODUCT  C's 64-bit products of the fields O1 caps, alone: no overflow, and i <= m gives
 *            i * s <= m * s.
 *   PLAN     load_header and load_buffers: a plan they pass has limits and buffers in order, and
 *            the arena has room for all that is put into it.
 *   TABLES   load_tables: so are the tables of a plan it passes, and every index entry is below its
 *            table's bound. With PLAN, a plan that passes H1 to T4 meets plan_ok.
 *   DECODE   load_decode_ops: op k goes into record k and raw_ok[k], and nothing else is written.
 *   SETS     load_sets_add and load_sets_covers: they stay in the room that OPS gives I1.
 *   D1       load_d1 and load_max_corner, on any op: they stay in it and in their own arrays, and
 *            write only their result.
 *   OPS      load_ops: each op it passes, in a plan that meets plan_ok, meets op_ok, and none of
 *            its loops leaves out an op.
 *   LOAD     fcp_load: it copies the blob, runs these four in order, and gives the plan only if
 *            each has passed it.
 *   CORNER   exec_addr against load_max_corner: no address passes the max corner.
 *   SPANS    the functions that give an op its arrays: each lies in the caller's arrays or in the
 *            arena's copy of the blob, and finding it changes nothing.
 *   ROOTS    exec_generic: every root it reads is in the table, and it writes only its output.
 *   TOP      fcp_execute with any number of ops: its arguments' checks, each op it runs, and which
 *            of the three functions below it goes to.
 *   RUN      exec_dft_affine, exec_dft_staged and exec_elementwise on an op that meets op_ok: every
 *            element they read or write is in the buffer, table or stage block it belongs to, and
 *            every codelet gets a run with room. They change nothing else. FCP_CBMC_CLASS picks the
 *            kind of op.
 *   FRAME    the same functions, one loop at a time: what one iteration of the loop may write.
 *
 * proofs/cbmc/codelet_harness.c is the last part: a codelet stays inside a run with room.
 *
 * No count is bounded here. A loop with no fixed bound has an invariant that CBMC proves. In RUN
 * and the codelets it is instead one iteration of any number, from any state that the iterations
 * before it may leave. With FCP_CBMC_REACH the places marked REACHED must be reached, and so must
 * each assertion: the assumptions can all hold at once, and none hides what another part names. */
#include <stddef.h>
#include <stdint.h>

#include "plan.h"

#define PRODUCT 1
#define PLAN 2
#define OPS 3
#define CORNER 4
#define SPANS 5
#define ROOTS 6
#define TOP 7
#define RUN 8
#define TABLES 9
#define FRAME 10
#define READ 11
#define DECODE 12
#define SETS 13
#define LOAD 14
#define D1 15
#ifndef FCP_CBMC_PART
#error "define FCP_CBMC_PART, the part to prove"
#endif

#ifdef FCP_CBMC_REACH
#define REACHED(text) __CPROVER_assert(0, "reach: " text)
/* Each assertion fails wherever it is reached, so one that holds in the proof for want of a case is
 * seen here: it does not fail. */
#define __CPROVER_assert(condition, text) __CPROVER_assert((condition) && 0, text)
#else
#define REACHED(text) ((void)0)
#endif

/* CBMC's own models: a function with no body returns any value. */
uint32_t nondet_u32(void);
uint64_t nondet_u64(void);
uint8_t nondet_u8(void);
void *__CPROVER_allocate(__CPROVER_size_t size, __CPROVER_bool zero);

/* CORNER and ROOTS take the products apart: the tool writes each a * b of exec_addr and
 * exec_generic as prove_product(a, b), and here the loader's overflow test is one too. */
uint64_t prove_product(uint64_t a, uint64_t b);
_Bool prove_product_overflow(uint64_t a, uint64_t b, uint64_t *p);
#if FCP_CBMC_PART == CORNER
#define __builtin_mul_overflow(a, b, p) prove_product_overflow(a, b, p)
#endif
#if FCP_CBMC_PART == TABLES
uint64_t prove_data(uint32_t t, uint64_t data);
#endif
/* RUN: the tool writes each loop as one iteration, whose number is prove_any, and an element
 * x.s.re[e] of an array as prove_src(&x.s)->re[e]. ROOTS: so it does in exec_generic. */
uint64_t prove_any(void *counters, uint32_t d);
struct exec_rspan;
struct exec_wspan;
const struct exec_wspan *prove_dst(const struct exec_wspan *s);
const struct exec_rspan *prove_src(const struct exec_rspan *s);
const struct exec_rspan *prove_aux(const struct exec_rspan *s);
const struct exec_wspan *prove_block(const struct exec_wspan *s);
const struct exec_wspan *prove_a(const struct exec_wspan *s);
const struct exec_wspan *prove_b(const struct exec_wspan *s);
/* OPS: the tool writes ops[k] and raw_ok[k] of load_ops as prove_ops(ops, k)[0] and
 * prove_raw_ok(raw_ok, k)[0], has its checks pass over an op for which prove_other holds, and has
 * each loop over the ops start at prove_first(no). */
uint32_t prove_first(uint32_t no);
uint32_t prove_other(uint32_t k);
const fcp_op_d *prove_ops(const fcp_op_d *ops, uint32_t k);
const uint32_t *prove_raw_ok(const uint32_t *raw_ok, uint32_t k);
/* DECODE: the tool names the record of op k and its word of raw_ok to the harness. LOAD: it writes
 * the plan at the arena's start as prove_plan(arena). */
fcp_op_d *prove_record(fcp_op_d *ops, uint32_t k);
uint32_t *prove_word(uint32_t *raw_ok, uint32_t k);
struct fcp_plan *prove_plan(uint8_t *arena);
#include "load.c"
#undef __builtin_mul_overflow
#include "exec.c"

static double *doubles(uint64_t n)
{
    return (double *)__CPROVER_allocate(n * sizeof(double), 0);
}

/* ---- The facts that one part proves and another assumes ---------------------------------- */

/* H3: the plan's limits. */
static uint32_t limits_ok(const struct fcp_plan *pl)
{
    return pl->n >= 1u && pl->n <= FCP_MAX_N && pl->work_elems <= FCP_MAX_N &&
           pl->n_buffers >= 2u && pl->n_buffers <= FCP_MAX_BUFFERS &&
           pl->n_tables <= FCP_MAX_TABLES && pl->n_ops >= 1u && pl->n_ops <= FCP_MAX_OPS;
}

/* B1 and S1: IN and OUT have the plan's length, and a SCRATCH buffer is inside the work area. */
static uint32_t buffer_ok(const struct fcp_plan *pl, uint32_t b)
{
    const fcp_buf_d *d = &pl->buffers[b];
    return d->len >= 1u && (b >= 2u ? (uint64_t)d->work_off + d->len <= pl->work_elems
                                    : d->len == pl->n && d->work_off == 0u);
}

/* T1. */
static uint32_t table_ok(const struct fcp_plan *pl, uint32_t t)
{
    const fcp_tab_d *d = &pl->tables[t];
    return (d->kind == FCP_TAB_COMPLEX || d->kind == FCP_TAB_INDEX_U32) && d->len >= 1u;
}

/* T2: a table's data is aligned and inside the blob. */
static uint32_t table_fits(const fcp_tab_d *d, uint64_t blob_len)
{
    const uint64_t size = (d->kind == FCP_TAB_COMPLEX ? 16u : 4u) * (uint64_t)d->len;
    return d->data % 8u == 0u && d->data <= blob_len && size <= blob_len - d->data;
}

/* All of it but T2, which only SPANS needs. */
static uint32_t plan_ok(const struct fcp_plan *pl)
{
    uint32_t ok = limits_ok(pl);
    for (uint32_t b = 0; b < FCP_MAX_BUFFERS; ++b) {
        ok = ok && (b >= pl->n_buffers || buffer_ok(pl, b));
    }
    for (uint32_t t = 0; t < FCP_MAX_TABLES; ++t) {
        ok = ok && (t >= pl->n_tables || table_ok(pl, t));
    }
    return ok;
}

static uint32_t count_ok(uint32_t c)
{
    return c >= 1u && c <= FCP_MAX_FIELD;
}

static uint32_t strides_ok(const fcp_slot_d *s)
{
    return s->inner <= FCP_MAX_FIELD && s->strides[0] <= FCP_MAX_FIELD &&
           s->strides[1] <= FCP_MAX_FIELD && s->strides[2] <= FCP_MAX_FIELD &&
           s->strides[3] <= FCP_MAX_FIELD;
}

/* O2 to O4 for a slot that names a buffer, whose max corner is hi. */
static uint32_t buffer_slot_ok(const struct fcp_plan *pl, const fcp_slot_d *s, uint64_t hi)
{
    if (s->target >= pl->n_buffers) {
        return 0;
    }
    if (s->kind == FCP_SLOT_AFFINE) {
        return hi < pl->buffers[s->target].len;
    }
    return s->kind == FCP_SLOT_INDEXED && s->index < pl->n_tables &&
           pl->tables[s->index].kind == FCP_TAB_INDEX_U32 && hi < pl->tables[s->index].len &&
           pl->tables[s->index].bound <= pl->buffers[s->target].len;
}

/* O1 to O4, and D3 for DST: what the executor needs of an op whose slots (DST, SRC, AUX) have the
 * max corners hi. */
static uint32_t op_ok(const struct fcp_plan *pl, const fcp_op_d *op, const uint64_t hi[3])
{
    const load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
    if (!sh.ok || !count_ok(op->counts[0]) || !count_ok(op->counts[1]) ||
        !count_ok(op->counts[2]) || !count_ok(op->counts[3]) || !strides_ok(&op->dst) ||
        !strides_ok(&op->src) || !strides_ok(&op->aux)) {
        return 0;
    }
    if (!buffer_slot_ok(pl, &op->dst, hi[0]) || op->dst.target == FCP_BUF_IN) {
        return 0;
    }
    if (sh.e[1] != 0u && !buffer_slot_ok(pl, &op->src, hi[1])) {
        return 0;
    }
    if (sh.aux == LOAD_AUX_NO) {
        return 1;
    }
    if (op->aux.kind != FCP_SLOT_AFFINE) {
        return 0;
    }
    if (sh.aux == LOAD_AUX_BUFFER) {
        return op->aux.target < pl->n_buffers && hi[2] < pl->buffers[op->aux.target].len;
    }
    return op->aux.target < pl->n_tables && pl->tables[op->aux.target].kind == FCP_TAB_COMPLEX &&
           hi[2] < pl->tables[op->aux.target].len;
}

/* The ops that go through the stage blocks. */
static uint32_t is_staged(const fcp_op_d *op)
{
    return op->opcode == FCP_OP_DFT &&
           ((op->op_flags & FCP_DFT_GENERIC) != 0u || op->dst.kind == FCP_SLOT_INDEXED ||
            op->src.kind == FCP_SLOT_INDEXED);
}

/* The kinds of op RUN takes one at a time. OPS proves that there is no other. */
static uint32_t class_of(const fcp_op_d *op)
{
    return op->opcode == FCP_OP_DFT ? (is_staged(op) ? 2u : 1u) : 1u + op->opcode;
}

/* The slots have the same elements, if both are AFFINE. */
static uint32_t same_place(const fcp_slot_d *a, const fcp_slot_d *b)
{
    return a->target == b->target && a->off == b->off && a->inner == b->inner &&
           a->strides[0] == b->strides[0] && a->strides[1] == b->strides[1] &&
           a->strides[2] == b->strides[2] && a->strides[3] == b->strides[3];
}

static uint32_t slot_kept(const fcp_slot_d *a, const fcp_slot_d *b)
{
    return a->kind == b->kind && a->index == b->index && same_place(a, b);
}

static uint32_t op_kept(const fcp_op_d *a, const fcp_op_d *b)
{
    return a->opcode == b->opcode && a->radix == b->radix && a->op_flags == b->op_flags &&
           a->counts[0] == b->counts[0] && a->counts[1] == b->counts[1] &&
           a->counts[2] == b->counts[2] && a->counts[3] == b->counts[3] && a->ndims == b->ndims &&
           a->pad == b->pad && slot_kept(&a->dst, &b->dst) && slot_kept(&a->src, &b->src) &&
           slot_kept(&a->aux, &b->aux);
}

static uint32_t same_r(const exec_rspan *a, const exec_rspan *b)
{
    return a->len == b->len && a->re == b->re && a->im == b->im;
}

static uint32_t same_w(const exec_wspan *a, const exec_wspan *b)
{
    return a->len == b->len && a->re == b->re && a->im == b->im;
}

/* The plan that the functions of a part work on, and what it was before they ran. */
static struct fcp_plan plan;
static struct fcp_plan given;

/* Any one byte of an object that is to stay as it is, and its value before. */
typedef struct kept_byte {
    const uint8_t *p;
    uint8_t was;
} kept_byte;

static kept_byte any_byte_of(const void *p, uint64_t size)
{
    const uint64_t at = nondet_u64();
    __CPROVER_assume(at < size);
    const uint8_t *byte = (const uint8_t *)p + at;
    return (kept_byte){.p = byte, .was = *byte};
}

/* Of what the functions of a part are to leave alone. */
static kept_byte watched;

/* What fcp_load itself sets, which its four stages leave alone. */
static uint32_t layout_kept(void)
{
    return plan.arena == given.arena && plan.blob_off == given.blob_off &&
           plan.blob_len == given.blob_len && plan.ops_off == given.ops_off &&
           plan.ivl_off == given.ivl_off && plan.max_ops == given.max_ops &&
           plan.arena_size == given.arena_size && plan.self == given.self && plan.tag == given.tag;
}

/* The rest of the plan, but for load_ops's work and exec_work_elems. */
static uint32_t plan_kept(void)
{
    uint32_t ok = plan.n == given.n && plan.flags == given.flags &&
                  plan.work_elems == given.work_elems && plan.n_buffers == given.n_buffers &&
                  plan.n_tables == given.n_tables && plan.n_ops == given.n_ops;
    for (uint32_t b = 0; b < FCP_MAX_BUFFERS; ++b) {
        ok = ok && plan.buffers[b].kind == given.buffers[b].kind &&
             plan.buffers[b].len == given.buffers[b].len &&
             plan.buffers[b].work_off == given.buffers[b].work_off;
    }
    for (uint32_t t = 0; t < FCP_MAX_TABLES; ++t) {
        ok = ok && plan.tables[t].kind == given.tables[t].kind &&
             plan.tables[t].flags == given.tables[t].flags &&
             plan.tables[t].len == given.tables[t].len &&
             plan.tables[t].bound == given.tables[t].bound &&
             plan.tables[t].data == given.tables[t].data;
    }
    return ok;
}

static uint32_t all_kept(void)
{
    return layout_kept() && plan_kept() && plan.work == given.work &&
           plan.exec_work_elems == given.exec_work_elems;
}

/* Any op of the plan. */
static fcp_op_d one;
static const fcp_op_d *the_op = &one;
/* Of each slot of the_op: its max corner, (count[0] - 1) * stride[0] and (elements - 1) * inner. */
static uint64_t corner[3];
static uint64_t batch[3];
static uint64_t inner[3];

static uint32_t slot_number(const fcp_slot_d *s)
{
    __CPROVER_assert(s == &the_op->dst || s == &the_op->src || s == &the_op->aux,
                     "a slot of the op");
    return s == &the_op->dst ? 0u : (s == &the_op->src ? 1u : 2u);
}

/* ---- PRODUCT ----------------------------------------------------------------------------- */

#if FCP_CBMC_PART == PRODUCT
void harness(void)
{
    const uint64_t i = nondet_u32();
    const uint64_t m = nondet_u32();
    const uint64_t s = nondet_u32();
    __CPROVER_assume(i <= m && m <= FCP_MAX_FIELD && s <= FCP_MAX_FIELD);
    uint64_t t = 0;
    const uint32_t over = __builtin_mul_overflow(m, s, &t);
    __CPROVER_assert(!over && t == m * s, "the overflow test passes and gives the product");
    __CPROVER_assert(m * s <= UINT64_C(1) << 56, "a product is at most 2^56");
    __CPROVER_assert(i * s <= m * s && (i != 0u || i * s == 0u),
                     "a product grows with its factor, from 0");
    if (i > m) { /* the control of the reach controls: they must see that this is not reached */
        __CPROVER_assert(i > m, "no factor is above the corner's");
    }
    REACHED("the end");
}
#endif

/* ---- PLAN and TABLES ----------------------------------------------------------------------- */

#if FCP_CBMC_PART == PLAN || FCP_CBMC_PART == TABLES || FCP_CBMC_PART == OPS ||                    \
    FCP_CBMC_PART == READ || FCP_CBMC_PART == DECODE || FCP_CBMC_PART == LOAD
static uint64_t arena_len;

/* The layout that fcp_load gives an arena for blob_len bytes. */
static void lay_out(uint64_t blob_len)
{
    const load_layout lay = load_layout_for(blob_len);
    plan.blob_off = lay.blob_off;
    plan.blob_len = blob_len;
    plan.ops_off = lay.ops_off;
    plan.ivl_off = lay.ivl_off;
    plan.max_ops = lay.max_ops;
    arena_len = lay.total;
}

/* The loader's context for a blob of any length. Its bytes are any bytes. In the core the plan is
 * the arena's first bytes; here it is an object of its own, and a write into those bytes is one
 * that any_byte sees. */
static load_ctx any_load(void)
{
    struct fcp_plan any;
    plan = any;
    const uint64_t blob_len = nondet_u64();
    __CPROVER_assume(blob_len <= FCP_MAX_BLOB_BYTES); /* fcp_load tests it */
    lay_out(blob_len);
    plan.arena = (uint8_t *)__CPROVER_allocate(arena_len, 0);
    given = plan;
    return (load_ctx){&plan, 0};
}

/* The arena is the plan, the blob's copy, the ops, and the room that raw_ok and then I1's intervals
 * take, in that order. */
static uint32_t parts_ok(void)
{
    const uint64_t no = plan.n_ops;
    return sizeof(struct fcp_plan) <= plan.blob_off &&
           plan.blob_off + plan.blob_len <= plan.ops_off && plan.ops_off % 8u == 0u &&
           plan.ops_off + no * sizeof(fcp_op_d) <= plan.ivl_off && plan.ivl_off % 8u == 0u &&
           plan.ivl_off + no * sizeof(uint32_t) <= arena_len &&
           plan.ivl_off + (2u * no + 2u) * sizeof(load_ivl) <= arena_len;
}

static const uint8_t *any_byte(void)
{
    const uint64_t at = nondet_u64();
    __CPROVER_assume(at < arena_len);
    return plan.arena + at;
}

/* READ. Nothing is said of the blob's bytes, and any read may be found out of range. */
uint32_t prove_zero(load_ctx *c, uint64_t off, uint64_t len)
{
    __CPROVER_assert(c->pl == &plan && layout_kept(), "a read is of the blob's copy");
    c->oob = nondet_u32();
    return nondet_u32();
}

static uint64_t any_le(load_ctx *c, uint32_t width)
{
    __CPROVER_assert(c->pl == &plan && layout_kept(), "a read is of the blob's copy");
    __CPROVER_assert(width == 1u || width == 2u || width == 4u || width == 8u, "READ's widths");
    c->oob = nondet_u32();
    const uint64_t v = nondet_u64();
    __CPROVER_assume(width == 8u || v < UINT64_C(1) << (8u * width));
    return v;
}
#endif

/* ---- READ -------------------------------------------------------------------------------- */

#if FCP_CBMC_PART == READ
/* Here the arena ends where the blob's copy does, so a read past the copy leaves the object. */
void harness(void)
{
    load_ctx c = any_load();
    c.oob = nondet_u32(); /* a read before this one may have been out of range */
    arena_len = plan.blob_off + plan.blob_len;
    plan.arena = (uint8_t *)__CPROVER_allocate(arena_len, 0);
    given = plan;
    const uint8_t *byte = any_byte();
    const uint8_t before = *byte;
    const uint64_t off = nondet_u64();
    const uint32_t width = nondet_u32();
    __CPROVER_assume(width == 1u || width == 2u || width == 4u || width == 8u);
    if (nondet_u32()) {
        const uint64_t v = load_le(&c, off, width);
        __CPROVER_assert(width == 8u || v < UINT64_C(1) << (8u * width),
                         "a field is below 2 to its width");
        const uint32_t j = nondet_u32();
        __CPROVER_assume(j < width);
        __CPROVER_assert(c.oob || (uint8_t)(v >> (8u * j)) == plan.arena[plan.blob_off + off + j],
                         "a field is the copy's bytes at its offset, the lowest first");
        REACHED("a field");
    } else {
        load_zero(&c, off, nondet_u64());
        REACHED("a run of zeros");
    }
    __CPROVER_assert(c.pl == &plan && all_kept() && *byte == before,
                     "a read changes nothing but the context's mark");
}
#endif

/* ---- PLAN and TABLES --------------------------------------------------------------------- */

#if FCP_CBMC_PART == PLAN || FCP_CBMC_PART == DECODE
uint64_t prove_le(load_ctx *c, uint64_t off, uint32_t width)
{
    return any_le(c, width);
}
#endif

#if FCP_CBMC_PART == PLAN
void harness(void)
{
    load_ctx c = any_load();
    const uint8_t *byte = any_byte();
    const uint8_t before = *byte;
    if (load_header(&c) != FCP_OK) {
        return;
    }
    __CPROVER_assert(layout_kept() && *byte == before && c.pl == &plan && !c.oob,
                     "H1 to H4 leave the arena, its layout and the context as they were");
    if (load_buffers(&c) == FCP_OK) {
        const uint32_t b = nondet_u32();
        __CPROVER_assert(limits_ok(&plan), "a plan that passes H1 to S2 meets limits_ok");
        __CPROVER_assert(plan.blob_len >= FCP_HEADER_BYTES, "its blob is a header or longer");
        __CPROVER_assert(b >= plan.n_buffers || buffer_ok(&plan, b), "each buffer meets buffer_ok");
        __CPROVER_assert(plan.n_ops <= plan.max_ops, "the arena has room for the ops");
        __CPROVER_assert(parts_ok(), "the parts of the arena are apart, each with its room");
        __CPROVER_assert(layout_kept(), "the arena's layout is as it was");
        __CPROVER_assert(c.pl == &plan && !c.oob, "the context is as it was");
        REACHED("a plan that passes H1 to S2");
    }
    /* Also of a plan that is refused: a write into the plan's own bytes could move what is read
     * before that, and here the plan is an object of its own. */
    __CPROVER_assert(*byte == before, "each byte of the arena is as it was");
}
#endif

#if FCP_CBMC_PART == TABLES
/* Any two tables, and any entry of the first, at entry_at in the blob: what is shown of them holds
 * of each. The invariants of load_tables's loops, in tools/cbmc_exec.py, are about these. */
uint32_t one_table;
uint32_t other_table;
uint32_t one_entry;
uint64_t entry_at;
const uint32_t *the_entry;
/* Any byte of the arena outside the blob's copy, and its value before load_tables. */
const uint8_t *outside;
uint8_t outside_was;

/* SPANS: load_le reads an entry as the executor does. Of the blob's other bytes nothing is known.
 */
uint64_t prove_le(load_ctx *c, uint64_t off, uint32_t width)
{
    const uint64_t v = any_le(c, width);
    return width == 4u && off == entry_at ? *the_entry : v;
}

/* T4 writes its marks into the data of table t. The two tables are chosen before and change nothing
 * that the loader does, so for each table that T4 comes to there is a run in which it is one of
 * them: it is enough to look at those. */
uint64_t prove_data(uint32_t t, uint64_t data)
{
    __CPROVER_assume(t == one_table || t == other_table);
    return data;
}

void harness(void)
{
    load_ctx c = any_load();
    const uint32_t b = nondet_u32();
    __CPROVER_assume(limits_ok(&plan) && b < plan.n_buffers && buffer_ok(&plan, b));
    one_table = nondet_u32();
    other_table = nondet_u32();
    one_entry = nondet_u32();
    entry_at = nondet_u64();
    __CPROVER_assume(plan.blob_len >= FCP_HEADER_BYTES &&
                     entry_at <= plan.blob_len - 4u); /* PLAN */
    the_entry = (const uint32_t *)(plan.arena + plan.blob_off + entry_at);
    outside = any_byte();
    __CPROVER_assume(outside < plan.arena + plan.blob_off ||
                     outside >= plan.arena + plan.blob_off + plan.blob_len);
    outside_was = *outside;
    if (load_tables(&c) == FCP_OK) {
        __CPROVER_assert(limits_ok(&plan) && buffer_ok(&plan, b),
                         "the plan still meets limits_ok and buffer_ok");
        __CPROVER_assert(layout_kept() && plan.n_ops == given.n_ops,
                         "the arena's layout is as it was, with room for the ops");
        __CPROVER_assert(c.pl == &plan && !c.oob, "the context is as it was");
        if (one_table < plan.n_tables) {
            const fcp_tab_d *d = &plan.tables[one_table];
            __CPROVER_assert(table_ok(&plan, one_table), "each table meets table_ok");
            __CPROVER_assert(table_fits(d, plan.blob_len),
                             "each table's data is aligned and inside the blob");
            if (d->kind == FCP_TAB_INDEX_U32 && one_entry < d->len &&
                entry_at == d->data + 4u * (uint64_t)one_entry) {
                __CPROVER_assert(*the_entry < d->bound, "each index entry is below its bound");
                REACHED("an index entry");
            }
        }
    }
    __CPROVER_assert(*outside == outside_was, /* or refused, as in PLAN */
                     "each byte of the arena but the blob's copy is as it was");
}
#endif

/* ---- DECODE and SETS: where load_ops writes in the arena ----------------------------------- */

#if FCP_CBMC_PART == DECODE
/* Record k and word k of raw_ok, as objects of just that size: a write past one of them leaves its
 * object. Each lies in its own part of the arena, and apart from those of the other ops. The loop
 * over the ops has a contract, in tools/cbmc_exec.py: an iteration writes these two, the context's
 * mark and nothing else. */
fcp_op_d record;
uint32_t word;

fcp_op_d *prove_record(fcp_op_d *ops, uint32_t k)
{
    __CPROVER_assert(k < plan.n_ops, "an op that is decoded is one of the plan's");
    __CPROVER_assert((const uint8_t *)ops == plan.arena + plan.ops_off &&
                         plan.ops_off + (k + 1u) * sizeof(fcp_op_d) <= plan.ivl_off,
                     "a record is in the ops' part of the arena");
    return &record;
}

uint32_t *prove_word(uint32_t *raw_ok, uint32_t k)
{
    __CPROVER_assert(k < plan.n_ops, "a word of raw_ok is of one of the plan's ops");
    __CPROVER_assert((const uint8_t *)raw_ok == plan.arena + plan.ivl_off &&
                         plan.ivl_off + (k + 1u) * sizeof(uint32_t) <= arena_len,
                     "a word of raw_ok is in raw_ok's part of the arena");
    REACHED("an op is decoded");
    return &word;
}

void harness(void)
{
    load_ctx c = any_load();
    c.oob = nondet_u32();
    __CPROVER_assume(limits_ok(&plan) && parts_ok());
    const uint8_t *byte = any_byte();
    const uint8_t before = *byte;
    load_decode_ops(&c);
    __CPROVER_assert(*byte == before, "decoding op k writes no byte but its record and raw_ok[k]");
    __CPROVER_assert(c.pl == &plan && all_kept(), "the plan is as it was");
}
#endif

#if FCP_CBMC_PART == SETS
/* The intervals are an object of exactly the room that OPS shows load_ops to give them. */
void harness(void)
{
    const uint64_t cap = nondet_u64();
    __CPROVER_assume(cap >= 1u && cap <= 2u * FCP_MAX_OPS + 2u);
    load_sets p = {.v = (load_ivl *)__CPROVER_allocate(cap * sizeof(load_ivl), 0),
                   .cap = cap,
                   .count = nondet_u64()};
    __CPROVER_assume(p.count <= cap);
    const load_sets was = p;
    if (nondet_u32()) {
        if (load_sets_add(&p, nondet_u64(), nondet_u64(), nondet_u64())) {
            REACHED("an interval is added");
        }
        __CPROVER_assert(p.count <= cap, "the intervals are no more than their room");
    } else {
        if (load_sets_covers(&p, nondet_u64(), nondet_u64(), nondet_u64())) {
            REACHED("an interval covers");
        }
        __CPROVER_assert(p.count == was.count, "a look adds no interval");
    }
    __CPROVER_assert(p.v == was.v && p.cap == was.cap, "the intervals' room is as it was");
}
#endif

/* ---- D1 ---------------------------------------------------------------------------------- */

#if FCP_CBMC_PART == D1
/* load_d1 and load_max_corner on any op at all, and any number of elements: nothing that O1 says of
 * them is needed. The op and the result are objects of their own, and all the memory that these
 * functions are given. */
void harness(void)
{
    fcp_op_d any_op;
    one = any_op;
    const uint32_t e = nondet_u32();
    const uint32_t at = nondet_u32();
    __CPROVER_assume(at < sizeof(one));
    const uint8_t before = ((const uint8_t *)&one)[at];
    if (nondet_u32()) {
        uint64_t extent = nondet_u64();
        const fcp_status s = load_d1(&one, e, &extent);
        __CPROVER_assert(s == FCP_OK || s == FCP_E_D1_DENSE, "load_d1 says OK or DENSE");
        if (one.counts[0] > 1u && one.counts[1] > 1u && one.counts[2] > 1u && one.counts[3] > 1u &&
            e > 1u) {
            if (s == FCP_OK) {
                REACHED("five terms tile their range");
            } else {
                REACHED("five terms do not");
            }
        }
    } else {
        const fcp_slot_d *slots[3] = {&one.dst, &one.src, &one.aux};
        const uint32_t i = nondet_u32();
        uint32_t bad = 0;
        __CPROVER_assume(i < 3u);
        load_max_corner(&one, slots[i], e, &bad);
        if (bad) {
            REACHED("a corner overflows");
        }
    }
    __CPROVER_assert(((const uint8_t *)&one)[at] == before,
                     "load_d1 and load_max_corner write nothing in the op");
}
#endif

/* ---- LOAD -------------------------------------------------------------------------------- */

#if FCP_CBMC_PART == LOAD
static const uint8_t *the_arena;
static uint64_t arena_bytes;
/* The plan is laid over the arena; and how many of the four stages have passed it, in order. */
static uint32_t laid, passed, refused;
/* The caller's blob: its bytes may change once they are copied, but fcp_load changes none. */
static const uint8_t *the_blob;
static kept_byte blob_byte;
/* Any byte of the arena, and its value before: byte number copied of the blob's copy, which is to
 * become is_now, or a byte outside it, with copied above every number. */
const uint8_t *any;
uint8_t was, is_now;
uint64_t copied;

/* The plan is the arena's first bytes; here it is an object of its own, as in the other parts. */
struct fcp_plan *prove_plan(uint8_t *arena)
{
    __CPROVER_assert(arena == the_arena && (uintptr_t)arena % FCP_ARENA_ALIGN == 0u &&
                         arena_bytes == arena_len && sizeof(struct fcp_plan) <= arena_len,
                     "the arena is aligned, and has the bytes that its layout needs");
    laid = 1;
    return &plan;
}

/* Stage number n of the four. If it passes the plan, it may have changed all of it but the layout.
 * If it does not, the plan is anything at all. What it does to the arena is shown in PLAN, TABLES,
 * DECODE and OPS. */
static fcp_status any_stage(load_ctx *c, uint32_t n)
{
    __CPROVER_assert(laid && passed == n && !refused, "the stages run in order, each once");
    __CPROVER_assert(c->pl == &plan && !c->oob && all_kept(),
                     "a stage finds the layout, and the plan as the stage before left it");
    __CPROVER_assert(*any == (copied < plan.blob_len ? is_now : was),
                     "a stage finds the blob's copy at blob_off, and nothing else is written");
    __CPROVER_assert(n == 0u || plan.n_ops <= plan.max_ops, "the arena has room for the ops");
    __CPROVER_assert(plan.blob_len <= FCP_MAX_BLOB_BYTES, "the blob is no longer than any may be");
    __CPROVER_assert(*blob_byte.p == blob_byte.was, "fcp_load writes no byte of the caller's blob");
    __CPROVER_havoc_object((void *)the_blob);
    blob_byte.was = *blob_byte.p;
    struct fcp_plan next;
    const uint32_t s = nondet_u32();
    if (s != FCP_OK) {
        refused = 1;
        plan = next;
        c->oob = nondet_u32();
        return (fcp_status)s;
    }
    next.arena = given.arena;
    next.arena_size = given.arena_size;
    next.blob_off = given.blob_off;
    next.blob_len = given.blob_len;
    next.ops_off = given.ops_off;
    next.ivl_off = given.ivl_off;
    next.max_ops = given.max_ops;
    next.self = given.self;
    next.tag = given.tag;
    __CPROVER_assume(n == 0u || next.n_ops <= next.max_ops); /* PLAN and TABLES */
    plan = next;
    given = plan;
    if (n == 2u &&
        copied < plan.blob_len) { /* T4 marks the entries, and takes the marks out again */
        is_now = nondet_u8();
        *(uint8_t *)any = is_now;
    }
    ++passed;
    return FCP_OK;
}

fcp_status prove_header(load_ctx *c)
{
    return any_stage(c, 0);
}

fcp_status prove_buffers(load_ctx *c)
{
    return any_stage(c, 1);
}

fcp_status prove_tables(load_ctx *c)
{
    return any_stage(c, 2);
}

fcp_status prove_all_ops(load_ctx *c)
{
    return any_stage(c, 3);
}

/* A call with any arguments. The arena is an object of the bytes that its layout needs, or of
 * arena_size if that is less; and of none if the blob is too long. */
void harness(void)
{
    const uint64_t blob_len = nondet_u64();
    const uint64_t arena_size = nondet_u64();
    const uint64_t needs = fcp_arena_size(blob_len);
    arena_bytes = arena_size < needs ? arena_size : needs;
    const uint64_t shift = nondet_u32() % FCP_ARENA_ALIGN;
    uint8_t *arena = (uint8_t *)__CPROVER_allocate(shift + arena_bytes, 0) + shift;
    const uint8_t *blob = (const uint8_t *)__CPROVER_allocate(needs == 0u ? 0u : blob_len, 0);
    the_arena = arena;
    the_blob = blob;
    laid = passed = refused = 0;

    struct fcp_plan any_plan_at_all;
    plan = (struct fcp_plan){0};
    lay_out(blob_len);
    plan.arena = arena;
    plan.arena_size = arena_size;
    given = plan;
    plan = any_plan_at_all;

    static const uint8_t none;
    const uint64_t at = nondet_u64();
    __CPROVER_assume(arena_bytes == 0u || at < arena_bytes);
    any = arena_bytes == 0u ? &none : arena + at;
    was = *any;
    copied = UINT64_MAX;
    if (arena_bytes == needs && needs != 0u && at >= given.blob_off &&
        at - given.blob_off < blob_len) {
        copied = at - given.blob_off;
        is_now = blob[copied];
    }

    const uint32_t no_byte = needs == 0u || blob_len == 0u;
    blob_byte = any_byte_of(no_byte ? &none : blob, no_byte ? 1u : blob_len);

    const fcp_plan *out = nondet_u32() ? NULL : &given;
    const uint32_t no_blob = nondet_u32() != 0u;
    const uint32_t no_arena = nondet_u32() != 0u;
    const uint32_t no_out = nondet_u32() != 0u;
    const fcp_status s = fcp_load(blob_len, no_blob ? NULL : blob, arena_size,
                                  no_arena ? NULL : arena, no_out ? NULL : &out);
    if (s == FCP_OK) {
        __CPROVER_assert(laid && passed == 4u && !refused, "a plan is given only by all four");
        __CPROVER_assert(!no_out && out == &plan, "the plan that is given is the arena's");
        __CPROVER_assert(plan.self == &plan && plan.tag == FCP_PLAN_TAG, "and it is marked so");
        given.self = &plan;
        given.tag = FCP_PLAN_TAG;
        __CPROVER_assert(all_kept(), "and else as the last stage left it");
        REACHED("a plan is given");
    } else {
        __CPROVER_assert(no_out || out == NULL, "a plan that is refused is not given");
        __CPROVER_assert(!laid || plan.tag != FCP_PLAN_TAG, "nor marked");
        __CPROVER_assert(!laid || refused || plan.n_ops > plan.max_ops,
                         "and a stage refused it, or its ops have no room");
    }
    __CPROVER_assert(*any == (laid && copied < blob_len ? is_now : was),
                     "fcp_load itself writes the blob's copy, and no other byte of the arena");
    __CPROVER_assert(*blob_byte.p == blob_byte.was, "fcp_load writes no byte of the caller's blob");
    if (!laid) {
        REACHED("a call is refused before the plan is laid out");
    }
}
#endif

/* ---- OPS --------------------------------------------------------------------------------- */

#if FCP_CBMC_PART == OPS
/* load_ops looks at each op in turn. one_op is any op, chosen before, and changes nothing that the
 * loader does: what holds after a loop for op one_op holds for each, and so does what is checked
 * inside it. The loops' invariants, in tools/cbmc_exec.py, say of op one_op that a loop which has
 * passed it returned no error for it: then the rules hold.
 * The checks of the other ops are passed over, so what else an iteration can do must be seen in the
 * one of one_op: it returns an error, or goes on to the next op, which next_op counts. If it could
 * end the loop or move k, some choice of one_op would show it. */
uint32_t one_op;
uint32_t next_op;
struct {
    uint32_t o1, o2, o3, o4, d3, staged;
} rules;
static uint32_t one_raw_ok;
/* The ops are decoded: once, and before anything reads them. */
static uint32_t decoded;
/* I1 has written an interval, in the room that raw_ok had. */
uint32_t i1_began;
static uint32_t corner_bad[3];

uint32_t prove_first(uint32_t no)
{
    __CPROVER_assert(next_op == no, "a loop over the ops ends after the last");
    next_op = 0;
    return 0;
}

uint32_t prove_other(uint32_t k)
{
    __CPROVER_assert(k == next_op, "a loop over the ops leaves none out");
    next_op = k + 1u;
    return k != one_op;
}

/* What parts_ok says of the arena rests on these. It must hold until a plan is refused, too. */
static uint32_t room_kept(void)
{
    return plan.n_ops == given.n_ops && layout_kept();
}

/* Op one_op is the_op. Of another op nothing is known, and it may differ from one read to the next.
 */
const fcp_op_d *prove_ops(const fcp_op_d *ops, uint32_t k)
{
    static fcp_op_d another;
    fcp_op_d any;
    __CPROVER_assert(decoded, "the ops are decoded before they are read");
    __CPROVER_assert(k < plan.n_ops && (const uint8_t *)ops == plan.arena + plan.ops_off &&
                         room_kept(),
                     "an op that load_ops reads is one of the plan's");
    another = any;
    return k == one_op ? the_op : &another;
}

const uint32_t *prove_raw_ok(const uint32_t *raw_ok, uint32_t k)
{
    __CPROVER_assert(k == one_op && k < plan.n_ops &&
                         (const uint8_t *)raw_ok == plan.arena + plan.ivl_off,
                     "raw_ok is read for one of the plan's ops");
    __CPROVER_assert(decoded, "the ops are decoded before they are read");
    __CPROVER_assert(!i1_began, "raw_ok is read before I1 takes its room");
    return &one_raw_ok;
}

/* The max corner of a slot of the op is some number, or it overflows: CORNER is about its value. */
uint64_t prove_max_corner(const fcp_op_d *op, const fcp_slot_d *s, uint32_t e, uint32_t *bad)
{
    const uint32_t i = slot_number(s);
    const load_schema sh = load_schema_of(op->opcode, op->radix, op->op_flags);
    __CPROVER_assert(op == the_op && e == sh.e[i], "the corner of the op's own elements");
    __CPROVER_assert(*bad == 0u, "a corner starts with no overflow noted");
    __CPROVER_assert(count_ok(op->counts[0]) && count_ok(op->counts[1]) &&
                         count_ok(op->counts[2]) && count_ok(op->counts[3]) && strides_ok(s) &&
                         e >= 1u && e <= FCP_MAX_RADIX,
                     "CORNER's range, which O1 gives");
    if (corner_bad[i]) {
        *bad = 1;
    }
    return corner[i];
}

/* DECODE: any op, in its own record. */
void prove_decode_ops(load_ctx *c)
{
    __CPROVER_assert(c->pl == &plan && limits_ok(&plan) && parts_ok() && layout_kept(),
                     "the ops are decoded into their part of the arena");
    __CPROVER_assert(!decoded && !i1_began,
                     "the ops are decoded once, before I1 takes raw_ok's room");
    decoded = 1;
    c->oob = nondet_u32();
}

/* SETS. D1 (below), I1 and F1 may say anything: nothing here rests on them. */
static uint32_t any_set(const load_sets *p)
{
    __CPROVER_assert((const uint8_t *)p->v == plan.arena + plan.ivl_off && room_kept() &&
                         p->cap == 2u * (uint64_t)plan.n_ops + 2u && p->count <= p->cap,
                     "I1's intervals have the room that parts_ok gives them");
    return nondet_u32();
}

uint32_t prove_sets_add(load_sets *p, uint64_t s, uint64_t lo, uint64_t hi)
{
    const uint32_t added = any_set(p);
    i1_began = 1;
    p->count = nondet_u64();
    __CPROVER_assume(p->count <= p->cap);
    return added;
}

uint32_t prove_sets_covers(const load_sets *p, uint64_t s, uint64_t lo, uint64_t hi)
{
    return any_set(p);
}

fcp_status prove_d1(const fcp_op_d *op, uint32_t e, uint64_t *extent)
{
    __CPROVER_assert(op == the_op, "D1 looks at one of the plan's ops");
    *extent = nondet_u64();
    return nondet_u32() ? FCP_OK : FCP_E_D1_DENSE;
}

/* The rules of op one_op: O1 and O2 are the core's own functions, and the others are written out.
 */
static void find_rules(void)
{
    const load_schema sh = load_schema_of(one.opcode, one.radix, one.op_flags);
    const fcp_slot_d *slots[3] = {&one.dst, &one.src, &one.aux};
    rules.o1 = load_o1(&one, one_raw_ok) == FCP_OK;
    rules.o2 = rules.o1 && load_o2(&plan, &one, sh) == FCP_OK;
    rules.o3 = rules.o4 = rules.o2;
    for (uint32_t i = 0; i < 3u; ++i) {
        if (rules.o2 && slots[i]->kind != FCP_SLOT_NONE) {
            const uint32_t is_table = i == 2u && sh.aux == LOAD_AUX_TABLE;
            rules.o3 = rules.o3 && !corner_bad[i] &&
                       corner[i] < load_slot_limit(&plan, slots[i], is_table);
        }
        if (rules.o2 && i < 2u && slots[i]->kind == FCP_SLOT_INDEXED) {
            rules.o4 = rules.o4 &&
                       plan.buffers[slots[i]->target].len >= plan.tables[slots[i]->index].bound;
        }
    }
    rules.d3 = one.dst.target != FCP_BUF_IN;
    rules.staged = is_staged(&one);
}

void harness(void)
{
    load_ctx c = any_load();
    const uint8_t *byte = any_byte();
    const uint8_t before = *byte;
    fcp_op_d any_op;
    one = any_op;
    the_op = &one;
    one_op = nondet_u32();
    one_raw_ok = nondet_u32();
    i1_began = 0;
    decoded = 0;
    next_op = plan.n_ops;
    __CPROVER_assume(plan_ok(&plan) && one_op < plan.n_ops && parts_ok());
    for (uint32_t i = 0; i < 3u; ++i) {
        corner[i] = nondet_u64();
        corner_bad[i] = nondet_u32();
    }
    find_rules();
    if (load_ops(&c) == FCP_OK) {
        const load_schema sh = load_schema_of(the_op->opcode, the_op->radix, the_op->op_flags);
        __CPROVER_assert(op_ok(&plan, the_op, corner), "an op that passes O1 to D3 meets op_ok");
        __CPROVER_assert(next_op == plan.n_ops, "the last loop over the ops ends after the last");
        __CPROVER_assert(plan_kept() && layout_kept() && op_kept(&one, &any_op),
                         "the plan and its ops are as they were");
        __CPROVER_assert(!corner_bad[0] && (sh.e[1] == 0u || !corner_bad[1]) &&
                             (sh.aux == LOAD_AUX_NO || !corner_bad[2]),
                         "no corner of an accepted op overflows");
        __CPROVER_assert(plan.exec_work_elems == plan.work_elems + FCP_STAGE_ELEMS ||
                             (plan.exec_work_elems == plan.work_elems && !is_staged(the_op)),
                         "a staged op has its stage blocks in the work area");
        __CPROVER_assert(class_of(the_op) >= 1u && class_of(the_op) <= 7u && class_of(the_op) != 6u,
                         "RUN's six kinds are all there are");
        REACHED("an op that passes");
    }
    __CPROVER_assert(*byte == before, /* or refused, as in PLAN */
                     "load_ops itself writes no byte of the arena");
}
#endif

/* ---- CORNER and ROOTS: products, by PRODUCT ------------------------------------------------ */

#if FCP_CBMC_PART == CORNER || FCP_CBMC_PART == ROOTS
/* The terms of the max corner, in the order of core/corner.h: (count - 1) * stride for the four
 * dimensions, then (e - 1) * inner. */
static uint64_t term_most[FCP_CORNER_TERMS];
static uint64_t term_stride[FCP_CORNER_TERMS];
static uint64_t term[FCP_CORNER_TERMS];
static uint32_t corner_calls;
static uint32_t address_calls;

_Bool prove_product_overflow(uint64_t a, uint64_t b, uint64_t *p)
{
    const uint32_t k = corner_calls++;
    __CPROVER_assert(k < FCP_CORNER_TERMS && a == term_most[k] && b == term_stride[k],
                     "a term of the corner");
    __CPROVER_assert(a <= FCP_MAX_FIELD && b <= FCP_MAX_FIELD, "PRODUCT's range");
    *p = term[k];
    return 0;
}

static uint64_t product_below(uint32_t k, uint64_t a, uint64_t b)
{
    __CPROVER_assert(k < FCP_CORNER_TERMS && a <= term_most[k] && b == term_stride[k],
                     "a term of an address, at most the corner's");
    __CPROVER_assert(term_most[k] <= FCP_MAX_FIELD && b <= FCP_MAX_FIELD, "PRODUCT's range");
    const uint64_t p = nondet_u64();
    __CPROVER_assume(p <= term[k] && (a != 0u || p == 0u));
    return p;
}

static void any_terms(const fcp_op_d *op, const fcp_slot_d *s, uint32_t e)
{
    for (uint32_t k = 0; k < FCP_CORNER_TERMS; ++k) {
        term_most[k] = (k < FCP_MAX_DIMS ? op->counts[k] : e) - 1u;
        term_stride[k] = k < FCP_MAX_DIMS ? s->strides[k] : s->inner;
        term[k] = nondet_u64();
        __CPROVER_assume(term[k] <= UINT64_C(1) << 56);
    }
}

static uint32_t any_field(void)
{
    const uint32_t x = nondet_u32();
    __CPROVER_assume(x <= FCP_MAX_FIELD);
    return x;
}
#endif

#if FCP_CBMC_PART == CORNER
uint64_t prove_product(uint64_t a, uint64_t b)
{
    return product_below(address_calls++, a, b);
}

/* In the core the slot is one of the op's own. Each is a case of its own here: with one pointer to
 * any of them, z3 had no answer after 8 minutes. */
static void of_slot(const fcp_op_d *op, const fcp_slot_d *s, const exec_inv *v, uint32_t e,
                    uint64_t j)
{
    any_terms(op, s, e);
    corner_calls = address_calls = 0;
    uint32_t bad = 0;
    const uint64_t hi = load_max_corner(op, s, e, &bad);
    __CPROVER_assert(corner_calls == FCP_CORNER_TERMS, "the corner has all its terms");
    const uint64_t a = exec_addr(s, v, j);
    __CPROVER_assert(address_calls == FCP_CORNER_TERMS, "the address has all its terms");
    __CPROVER_assert(!bad && hi < UINT64_C(1) << 59, "no corner overflows");
    __CPROVER_assert(a <= hi, "no address passes the corner");
    __CPROVER_assert(j != 0u || a + term[4] <= hi, "nor do the invocation's other elements");
    __CPROVER_assert(j != 0u || v->i[0] != 0u || a + term[0] + term[4] <= hi,
                     "nor do dimension 0's other invocations");
    __CPROVER_assert(s->off + term[4] <= hi, "nor do the elements at the slot's offset");
    REACHED("an address");
}

void harness(void)
{
    fcp_op_d op;
    exec_inv v;
    op.dst.off = nondet_u32();
    op.dst.inner = any_field();
    op.src.off = nondet_u32();
    op.src.inner = any_field();
    op.aux.off = nondet_u32();
    op.aux.inner = any_field();
    for (uint32_t d = 0; d < FCP_MAX_DIMS; ++d) {
        op.counts[d] = any_field();
        op.dst.strides[d] = any_field();
        op.src.strides[d] = any_field();
        op.aux.strides[d] = any_field();
        v.i[d] = nondet_u32();
        __CPROVER_assume(op.counts[d] >= 1u && v.i[d] < op.counts[d]);
    }
    const uint32_t e = nondet_u32();
    const uint64_t j = nondet_u32();
    __CPROVER_assume(e <= FCP_MAX_RADIX && j < e);
    const uint32_t which = nondet_u32();
    if (which == 0u) {
        of_slot(&op, &op.dst, &v, e, j);
    } else if (which == 1u) {
        of_slot(&op, &op.src, &v, e, j);
    } else {
        of_slot(&op, &op.aux, &v, e, j);
    }
}
#endif

#if FCP_CBMC_PART == ROOTS
/* The roots, and the stage blocks A and B, as exec_generic is given them. */
static exec_rspan the_roots;
static exec_wspan block_a, block_b;

uint64_t prove_product(uint64_t a, uint64_t b)
{
    return product_below(4, a, b);
}

const exec_rspan *prove_aux(const exec_rspan *s)
{
    __CPROVER_assert(same_r(s, &the_roots), "a root is read in the table's arrays");
    return s;
}

const exec_wspan *prove_a(const exec_wspan *s)
{
    __CPROVER_assert(same_w(s, &block_a), "an input is read in stage block A");
    return s;
}

const exec_wspan *prove_b(const exec_wspan *s)
{
    __CPROVER_assert(same_w(s, &block_b), "an output is written in stage block B");
    return s;
}

void harness(void)
{
    fcp_op_d op;
    fcp_slot_d aux;
    const uint32_t r = nondet_u32();
    __CPROVER_assume(r >= 1u && r <= FCP_MAX_RADIX);
    aux.off = nondet_u32();
    aux.inner = any_field();
    any_terms(&op, &aux, r);
    const uint64_t len = nondet_u32();
    __CPROVER_assume(aux.off + term[4] < len);
    const exec_rspan roots = {.len = len, .re = doubles(len), .im = doubles(len)};
    const uint64_t all = FCP_MAX_RADIX; /* RUN: they are the two stage blocks */
    const exec_wspan a = {.len = all, .re = doubles(all), .im = doubles(all)};
    exec_wspan b = {.len = all, .re = doubles(all), .im = doubles(all)};
    the_roots = roots;
    block_a = a;
    block_b = b;
    const fcp_slot_d was = aux;
    const uint32_t w = nondet_u32() % 4u;
    watched = any_byte_of(w == 0u ? a.re : (w == 1u ? a.im : (w == 2u ? roots.re : roots.im)),
                          8u * (w < 2u ? r : len));
    exec_generic(&b, &a, &roots, &aux, r);
    __CPROVER_assert(slot_kept(&aux, &was) && same_r(&roots, &the_roots) && same_w(&a, &block_a) &&
                         same_w(&b, &block_b) && *watched.p == watched.was,
                     "a GENERIC DFT writes nothing but stage block B");
    REACHED("the end");
}
#endif

/* ---- SPANS and TOP: a loaded plan in its arena --------------------------------------------- */

#if FCP_CBMC_PART == SPANS || FCP_CBMC_PART == TOP
/* A plan of any size that PLAN passes, laid out as fcp_load lays it out. */
static void any_plan(void)
{
    struct fcp_plan any;
    plan = any;
    const uint64_t blob_len = nondet_u64();
    __CPROVER_assume(blob_len <= FCP_MAX_BLOB_BYTES);
    const load_layout lay = load_layout_for(blob_len);
    plan.arena = (uint8_t *)__CPROVER_allocate(lay.total, 0);
    __CPROVER_assume((uintptr_t)plan.arena % FCP_ARENA_ALIGN == 0u);
    plan.blob_off = lay.blob_off;
    plan.blob_len = blob_len;
    plan.ops_off = lay.ops_off;
    plan.exec_work_elems = plan.work_elems + (nondet_u32() ? FCP_STAGE_ELEMS : 0u);
    __CPROVER_assume(plan_ok(&plan) && plan.n_ops <= lay.max_ops); /* PLAN, TABLES */
}
#endif

#if FCP_CBMC_PART == SPANS
static uint32_t same_call(const exec_ctx *a, const exec_ctx *b)
{
    return a->pl == b->pl && a->n == b->n && a->in_re == b->in_re && a->in_im == b->in_im &&
           a->out_re == b->out_re && a->out_im == b->out_im && a->work_elems == b->work_elems &&
           a->work_re == b->work_re && a->work_im == b->work_im;
}

/* [p, p + n) are n aligned elements of size bytes inside [lo, lo + room). */
static uint32_t inside(const void *p, uint64_t n, uint64_t size, const void *lo, uint64_t room)
{
    const uint64_t at = (uint64_t)__CPROVER_POINTER_OFFSET(p) - __CPROVER_POINTER_OFFSET(lo);
    return __CPROVER_same_object(p, lo) && at <= room && n * size <= room - at &&
           (uintptr_t)p % size == 0u && __CPROVER_r_ok(p, n * size);
}

void harness(void)
{
    any_plan();
    const uint64_t work_elems = nondet_u64();
    __CPROVER_assume(work_elems >= plan.exec_work_elems);
    /* No plan uses more of a longer work array, and an access past this one is reported. */
    const uint64_t work = work_elems < UINT64_C(1) << 33 ? work_elems : UINT64_C(1) << 33;
    const uint64_t n = plan.n;
    const uint32_t in_place = nondet_u32();
    const uint32_t no_work = work_elems == 0u && nondet_u32();
    double *const out_re = doubles(n);
    double *const out_im = doubles(n);
    const exec_ctx c = {.pl = &plan,
                        .n = n,
                        .in_re = in_place ? out_re : doubles(n),
                        .in_im = in_place ? out_im : doubles(n),
                        .out_re = out_re,
                        .out_im = out_im,
                        .work_elems = work_elems,
                        .work_re = no_work ? NULL : doubles(work),
                        .work_im = no_work ? NULL : doubles(work)};
    __CPROVER_assume((uintptr_t)c.in_re % 8u == 0u && (uintptr_t)c.in_im % 8u == 0u &&
                     (uintptr_t)c.out_re % 8u == 0u && (uintptr_t)c.out_im % 8u == 0u &&
                     (uintptr_t)c.work_re % 8u == 0u && (uintptr_t)c.work_im % 8u == 0u);
    const exec_ctx call = c;
    given = plan;
    const double *const arrays[6] = {c.in_re, c.in_im, c.out_re, c.out_im, c.work_re, c.work_im};
    const uint32_t w = nondet_u32();
    if (w < 6u) {
        watched = any_byte_of(arrays[w], 8u * (w < 4u ? n : work));
    } else {
        watched = any_byte_of(plan.arena, load_layout_for(plan.blob_len).total);
    }

    const uint32_t b = nondet_u32();
    __CPROVER_assume(b < plan.n_buffers);
    const uint64_t len = plan.buffers[b].len;
    if (b != FCP_BUF_IN) {
        const exec_wspan w = exec_write_span(&c, b);
        const double *re = b == FCP_BUF_OUT ? c.out_re : c.work_re + plan.buffers[b].work_off;
        const double *im = b == FCP_BUF_OUT ? c.out_im : c.work_im + plan.buffers[b].work_off;
        __CPROVER_assert(w.len == len && w.re == re && w.im == im &&
                             inside(w.re, len, 8, re, 8 * len) && inside(w.im, len, 8, im, 8 * len),
                         "a DST's array is its buffer");
    }
    const exec_rspan r = exec_read_span(&c, b);
    const double *re = b == FCP_BUF_IN    ? c.in_re
                       : b == FCP_BUF_OUT ? c.out_re
                                          : c.work_re + plan.buffers[b].work_off;
    const double *im = b == FCP_BUF_IN    ? c.in_im
                       : b == FCP_BUF_OUT ? c.out_im
                                          : c.work_im + plan.buffers[b].work_off;
    __CPROVER_assert(r.len == len && r.re == re && r.im == im &&
                         inside(r.re, len, 8, re, 8 * len) && inside(r.im, len, 8, im, 8 * len),
                     "a SRC's array is its buffer");

    if (plan.exec_work_elems == plan.work_elems + FCP_STAGE_ELEMS) {
        const uint32_t k = nondet_u32();
        __CPROVER_assume(k < 2u);
        const exec_wspan g = exec_stage(&c, k);
        const uint64_t past = (uint64_t)plan.work_elems + k * FCP_MAX_RADIX;
        __CPROVER_assert(g.len == FCP_MAX_RADIX && g.re == c.work_re + past &&
                             g.im == c.work_im + past &&
                             inside(g.re, g.len, 8, c.work_re, 8 * work) &&
                             inside(g.im, g.len, 8, c.work_im, 8 * work),
                         "a stage block lies past the plan's SCRATCH, in the work area");
    }

    const uint64_t at = nondet_u64();
    const exec_rslot plain_r = {.s = r, .ix = {.len = 0, .v = 0}, .indexed = 0};
    const exec_wspan to = exec_write_span(&c, b != FCP_BUF_IN ? b : FCP_BUF_OUT);
    const exec_wslot plain_w = {.s = to, .ix = {.len = 0, .v = 0}, .indexed = 0};
    __CPROVER_assert(exec_elem_r(&plain_r, at) == at && exec_elem_w(&plain_w, at) == at,
                     "an AFFINE element is at its address");

    /* CORNER has the value of an address. */
    fcp_slot_d any_slot;
    exec_inv any_inv;
    const fcp_slot_d slot = any_slot;
    const exec_inv inv = any_inv;
    (void)exec_addr(&slot, &inv, at);
    __CPROVER_assert(slot_kept(&slot, &any_slot) && inv.i[0] == any_inv.i[0] &&
                         inv.i[1] == any_inv.i[1] && inv.i[2] == any_inv.i[2] &&
                         inv.i[3] == any_inv.i[3] && same_r(&plain_r.s, &r) && !plain_r.indexed &&
                         !plain_w.indexed,
                     "finding an address or an element changes no slot");

    const uint32_t t = nondet_u32();
    if (t < plan.n_tables) {
        const fcp_tab_d *d = &plan.tables[t];
        __CPROVER_assume(table_fits(d, plan.blob_len));
        const uint8_t *data = plan.arena + plan.blob_off + d->data;
        if (d->kind == FCP_TAB_COMPLEX) {
            const exec_rspan s = exec_table_span(&c, t);
            __CPROVER_assert(s.len == d->len && inside(s.re, s.len, 8, data, 8 * s.len) &&
                                 inside(s.im, s.len, 8, data + 8 * s.len, 8 * s.len),
                             "a COMPLEX table's arrays are its data");
            REACHED("a COMPLEX table");
        } else {
            const exec_ispan s = exec_index_span(&c, t);
            __CPROVER_assert(s.len == d->len && inside(s.v, s.len, 4, data, 4 * s.len),
                             "an INDEX_U32 table's array is its data");
            const uint64_t q = nondet_u64();
            __CPROVER_assume(q < s.len);
            load_ctx l = {&plan, 0};
            __CPROVER_assert(load_le(&l, d->data + 4u * q, 4) == s.v[q] && !l.oob,
                             "the loader read an entry as the executor does");
            const exec_rslot rs = {.s = r, .ix = s, .indexed = 1};
            const exec_wslot ws = {.s = to, .ix = s, .indexed = 1};
            __CPROVER_assert(exec_elem_r(&rs, q) == s.v[q] && exec_elem_w(&ws, q) == s.v[q],
                             "an INDEXED element is the table's entry");
            __CPROVER_assert(same_r(&rs.s, &r) && rs.ix.v == s.v && ws.ix.v == s.v &&
                                 rs.ix.len == s.len && ws.ix.len == s.len && rs.indexed == 1u &&
                                 ws.indexed == 1u,
                             "nor does finding one in a table");
            REACHED("an INDEX_U32 table");
        }
    }
    __CPROVER_assert(all_kept() && same_call(&c, &call) && *watched.p == watched.was,
                     "finding an op's arrays and elements changes nothing");
}
#endif

#if FCP_CBMC_PART == TOP || FCP_CBMC_PART == RUN || FCP_CBMC_PART == FRAME
/* The arguments of the call. */
static exec_ctx args;

static uint32_t of_the_call(const exec_ctx *c)
{
    return c->pl == &plan && c->n == plan.n && c->n == args.n && c->in_re == args.in_re &&
           c->in_im == args.in_im && c->out_re == args.out_re && c->out_im == args.out_im &&
           c->work_elems == args.work_elems && c->work_elems >= plan.exec_work_elems &&
           c->work_re == args.work_re && c->work_im == args.work_im;
}
#endif

#if FCP_CBMC_PART == TOP
static uint32_t is_aligned(const double *p)
{
    return (uintptr_t)p % 8u == 0u;
}

/* What RUN assumes of a call of one of the three functions that run an op, but for op_ok: OPS. */
static void any_op_runs(const exec_ctx *c, const fcp_op_d *op, uint32_t its_kind)
{
    __CPROVER_assert(of_the_call(c),
                     "an op runs on the caller's arrays, which have the plan's lengths");
    __CPROVER_assert(all_kept() && plan.tag == FCP_PLAN_TAG && plan.self == &plan &&
                         *watched.p == watched.was,
                     "an op finds the plan and its arena as fcp_execute did");
    __CPROVER_assert(c->in_re != NULL && c->in_im != NULL && c->out_re != NULL &&
                         c->out_im != NULL &&
                         (c->work_elems == 0u || (c->work_re != NULL && c->work_im != NULL)),
                     "no array that an op runs on is NULL");
    __CPROVER_assert(is_aligned(c->in_re) && is_aligned(c->in_im) && is_aligned(c->out_re) &&
                         is_aligned(c->out_im) && is_aligned(c->work_re) && is_aligned(c->work_im),
                     "the arrays that an op runs on are aligned");
    const uint64_t at = (uint64_t)__CPROVER_POINTER_OFFSET(op) - plan.ops_off;
    __CPROVER_assert(__CPROVER_same_object(op, plan.arena) && at % sizeof(fcp_op_d) == 0u &&
                         at / sizeof(fcp_op_d) < plan.n_ops && __CPROVER_r_ok(op, sizeof(fcp_op_d)),
                     "an op that runs is one of the plan's");
    __CPROVER_assert(its_kind, "an op goes to the function for its kind");
    REACHED("an op runs");
}

uint32_t prove_dft_affine(const exec_ctx *c, const fcp_op_d *op)
{
    any_op_runs(c, op, class_of(op) == 1u);
    return nondet_u32();
}

uint32_t prove_dft_staged(const exec_ctx *c, const fcp_op_d *op)
{
    any_op_runs(c, op, class_of(op) == 2u);
    return nondet_u32();
}

void prove_elementwise(const exec_ctx *c, const fcp_op_d *op)
{
    any_op_runs(c, op, class_of(op) >= 3u && class_of(op) <= 7u && class_of(op) != 6u);
}

/* An array, aligned or not, or NULL. fcp_execute itself uses no element, whatever lengths the call
 * gives: this one has none, so that an access would be reported. */
static double *array_or_null(void)
{
    uint8_t *object = __CPROVER_allocate(7u, 0);
    return nondet_u32() ? (double *)(object + (nondet_u32() & 7u)) : NULL;
}

void harness(void)
{
    any_plan();
    const struct fcp_plan *self = nondet_u32() ? &plan : NULL;
    plan.self = self;
    args.n = nondet_u64();
    args.work_elems = nondet_u64();
    args.out_re = array_or_null();
    args.out_im = array_or_null();
    args.in_re = nondet_u32() ? args.out_re : array_or_null();
    args.in_im = nondet_u32() ? args.out_im : array_or_null();
    args.work_re = array_or_null();
    args.work_im = array_or_null();
    given = plan;
    watched = any_byte_of(plan.arena, load_layout_for(plan.blob_len).total);
    /* What a caller may ask of a plan before it runs it. */
    (void)fcp_plan_n(&plan);
    (void)fcp_plan_flags(&plan);
    (void)fcp_plan_work(&plan);
    __CPROVER_assert(fcp_plan_work_elems(&plan) == plan.exec_work_elems && all_kept() &&
                         *watched.p == watched.was,
                     "asking for a plan's values changes nothing");
    const fcp_status s =
        fcp_execute(nondet_u32() ? &plan : NULL, args.n, args.in_re, args.in_im, args.out_re,
                    args.out_im, args.work_elems, args.work_re, args.work_im);
    __CPROVER_assert(s != FCP_OK || (plan.tag == FCP_PLAN_TAG && plan.self == &plan &&
                                     args.n == plan.n && args.work_elems >= plan.exec_work_elems),
                     "only a loaded plan with its own lengths runs");
    __CPROVER_assert(all_kept() && *watched.p == watched.was,
                     "but for its ops, fcp_execute writes nothing to the plan or its arena");
}
#endif

/* ---- RUN ----------------------------------------------------------------------------------- */

#if FCP_CBMC_PART == RUN || FCP_CBMC_PART == FRAME
static load_schema schema;
/* The arrays that the op has asked for: DST's, the stage blocks, and those that it reads and the
 * index tables, each with the buffer or table that it was asked for. SRC and AUX are read, and DST
 * and SRC may be INDEXED, so there are at most two of each. */
static exec_wspan dst;
static exec_wspan stage[2];
static struct {
    uint32_t is_table, id;
    exec_rspan s;
    kept_byte byte;
} read_from[2];
static uint32_t read_count;
static struct {
    uint32_t id;
    exec_ispan s;
    kept_byte byte;
} index_from[2];
static uint32_t index_count;
/* Of each slot of the_op: the last address that was asked for of an invocation's first element. RUN
 * only: to FRAME it would be one more thing that a loop writes. */
static uint64_t first[3];

/* The arrays s were given for buffer or table id, or are the rest of those from element at. */
static uint32_t is_rest(const exec_rspan *s, uint64_t at, uint32_t k, uint32_t is_table,
                        uint32_t id)
{
    const exec_rspan *all = &read_from[k].s;
    return k < read_count && read_from[k].is_table == is_table && read_from[k].id == id &&
           at <= all->len && s->len == all->len - at && s->re == all->re + at &&
           s->im == all->im + at;
}

static uint32_t is_from(const exec_rspan *s, uint64_t at, uint32_t is_table, uint32_t id)
{
    return is_rest(s, at, 0, is_table, id) || is_rest(s, at, 1, is_table, id);
}

/* The tool names the arrays to the harness at each place where an op uses an element of one: they
 * are those of the slot then, and not only when the op asked for them. */
const exec_wspan *prove_dst(const exec_wspan *s)
{
    __CPROVER_assert(same_w(s, &dst), "DST's elements are in DST's arrays");
    return s;
}

/* An op writes nothing to an array that it reads: a byte of each is as it was. */
static uint32_t reads_kept(void)
{
    return (read_count < 1u || *read_from[0].byte.p == read_from[0].byte.was) &&
           (read_count < 2u || *read_from[1].byte.p == read_from[1].byte.was) &&
           (index_count < 1u || *index_from[0].byte.p == index_from[0].byte.was) &&
           (index_count < 2u || *index_from[1].byte.p == index_from[1].byte.was);
}

/* In the core DST may be in an array that is read, so what is there may change between two reads.
 * No access may depend on that. (In FRAME it would be one more thing that a loop writes.) */
static void any_doubles(const exec_rspan *s)
{
#if FCP_CBMC_PART == RUN
    __CPROVER_assert(reads_kept(), "an op writes nothing to the arrays that it reads");
    __CPROVER_havoc_object((void *)s->re);
    __CPROVER_havoc_object((void *)s->im);
    read_from[0].byte.was = read_count < 1u ? 0u : *read_from[0].byte.p;
    read_from[1].byte.was = read_count < 2u ? 0u : *read_from[1].byte.p;
#endif
}

const exec_rspan *prove_src(const exec_rspan *s)
{
    any_doubles(s);
    __CPROVER_assert(is_from(s, 0, 0, the_op->src.target), "SRC's elements are in SRC's arrays");
    return s;
}

const exec_rspan *prove_aux(const exec_rspan *s)
{
    any_doubles(s);
    __CPROVER_assert(is_from(s, 0, schema.aux == LOAD_AUX_TABLE, the_op->aux.target),
                     "AUX's elements are in AUX's arrays");
    return s;
}

const exec_wspan *prove_block(const exec_wspan *s)
{
    __CPROVER_assert(same_w(s, &stage[0]) || same_w(s, &stage[1]),
                     "a staged element is in a stage block");
    return s;
}

/* The arrays that the span is in hold any values. */
static void any_values(exec_wspan s)
{
    __CPROVER_havoc_object(s.re);
    __CPROVER_havoc_object(s.im);
}

/* A loop over dimension d, or over an invocation's elements (d is 0), as one iteration of any
 * number: all that an iteration before may have written gets any value, then the body runs if the
 * loop's test holds. If it does not, that is a state after the loop. What an iteration may write is
 * what FRAME proves of each loop: the counters of the loops inside it, the arrays of DST and, in
 * exec_dft_staged, the stage blocks. (exec_dft_affine leaves i[0] at 0.) */
uint64_t prove_any(void *counters, uint32_t d)
{
    exec_inv *v = counters;
    __CPROVER_assert(dst.re != NULL && dst.im != NULL, "DST's arrays are found before the loops");
    for (uint32_t k = FCP_CBMC_CLASS == 1 ? 1u : 0u; k < d; ++k) {
        v->i[k] = nondet_u64();
    }
    any_values(dst);
    if (FCP_CBMC_CLASS == 2) {
        __CPROVER_assert(stage[0].re != NULL && stage[1].re != NULL,
                         "the stage blocks are found before the loops");
        any_values(stage[0]);
        any_values(stage[1]);
    }
    return nondet_u64();
}

/* CORNER: an address of the slot, with the room it leaves below the corner. */
uint64_t prove_addr(const fcp_slot_d *s, const exec_inv *v, uint64_t j)
{
    const uint32_t i = slot_number(s);
    __CPROVER_assert(v->i[0] < the_op->counts[0] && v->i[1] < the_op->counts[1] &&
                         v->i[2] < the_op->counts[2] && v->i[3] < the_op->counts[3],
                     "an address of one of the op's invocations");
    __CPROVER_assert(j < schema.e[i] && schema.e[i] <= FCP_MAX_RADIX,
                     "an address of one of the invocation's elements");
    const uint64_t a = nondet_u64();
    __CPROVER_assume(a <= corner[i]);
    __CPROVER_assume(j != 0u || a + inner[i] <= corner[i]);
    __CPROVER_assume(j != 0u || v->i[0] != 0u || a + batch[i] + inner[i] <= corner[i]);
#if FCP_CBMC_PART == RUN
    first[i] = j == 0u ? a : first[i];
#endif
    return a;
}

/* An array is asked for with the call's own arguments, for the slot of the op that names it. */
static void any_span(const exec_ctx *c, uint32_t named)
{
    __CPROVER_assert(of_the_call(c), "an array is one of the call's");
    __CPROVER_assert(named, "an array is the one that the op's slot names");
}

/* SPANS: an array of exactly the length that the buffer or the table declares. */
exec_wspan prove_write_span(const exec_ctx *c, uint32_t id)
{
    __CPROVER_assert(id < plan.n_buffers && id != FCP_BUF_IN, "DST is a buffer and not IN");
    any_span(c, id == the_op->dst.target);
    const uint64_t len = plan.buffers[id].len;
    dst = (exec_wspan){.len = len, .re = doubles(len), .im = doubles(len)};
    return dst;
}

/* A stage block is an array of its own: an access past it is not in the work area to CBMC. */
exec_wspan prove_stage(const exec_ctx *c, uint32_t block)
{
    __CPROVER_assert(block < 2u, "a stage block is A or B");
    any_span(c, is_staged(the_op));
    stage[block] = (exec_wspan){
        .len = FCP_MAX_RADIX, .re = doubles(FCP_MAX_RADIX), .im = doubles(FCP_MAX_RADIX)};
    return stage[block];
}

static exec_rspan any_read(uint32_t is_table, uint32_t id, uint64_t len)
{
    exec_rspan s = {.len = len, .re = doubles(len), .im = doubles(len)};
    const uint32_t k = read_count++;
    __CPROVER_assert(k < 2u, "an op asks once for the arrays of a slot that it reads");
    read_from[k].is_table = is_table;
    read_from[k].id = id;
    read_from[k].s = s;
    read_from[k].byte = any_byte_of(nondet_u32() ? s.re : s.im, 8u * len);
    /* In the core two slots that name one buffer get the same arrays. Here they may also get two
     * that are apart, so that an access to the wrong one shows. */
    if (!is_table && id == the_op->dst.target && dst.re != NULL && nondet_u32()) {
        s = (exec_rspan){.len = len, .re = dst.re, .im = dst.im};
    } else if (k == 1u && read_from[0].is_table == is_table && read_from[0].id == id &&
               nondet_u32()) {
        s = read_from[0].s;
    }
    read_from[k].s = s;
    return s;
}

exec_rspan prove_read_span(const exec_ctx *c, uint32_t id)
{
    __CPROVER_assert(id < plan.n_buffers, "a slot that is read names a buffer");
    any_span(c, (schema.e[1] != 0u && id == the_op->src.target) ||
                    (schema.aux == LOAD_AUX_BUFFER && id == the_op->aux.target));
    return any_read(0, id, plan.buffers[id].len);
}

exec_rspan prove_table_span(const exec_ctx *c, uint32_t t)
{
    __CPROVER_assert(t < plan.n_tables && plan.tables[t].kind == FCP_TAB_COMPLEX,
                     "AUX names a COMPLEX table");
    any_span(c, schema.aux == LOAD_AUX_TABLE && t == the_op->aux.target);
    return any_read(1, t, plan.tables[t].len);
}

exec_ispan prove_index_span(const exec_ctx *c, uint32_t t)
{
    __CPROVER_assert(t < plan.n_tables && plan.tables[t].kind == FCP_TAB_INDEX_U32,
                     "an INDEXED slot names an INDEX_U32 table");
    any_span(c, (the_op->dst.kind == FCP_SLOT_INDEXED && t == the_op->dst.index) ||
                    (the_op->src.kind == FCP_SLOT_INDEXED && t == the_op->src.index));
    const uint64_t len = plan.tables[t].len;
    exec_ispan s = {.len = len, .v = (const uint32_t *)__CPROVER_allocate(4u * len, 0)};
    const uint32_t k = index_count++;
    __CPROVER_assert(k < 2u, "an op asks once for the index table of an INDEXED slot");
    if (k == 1u && index_from[0].id == t && nondet_u32()) {
        s = index_from[0].s; /* the same table, as above */
    }
    index_from[k].id = t;
    index_from[k].s = s;
    index_from[k].byte = any_byte_of(s.v, 4u * len);
    return s;
}

/* An element's place in its buffer. An entry is below its table's bound: T3, by TABLES. */
static uint64_t any_elem(uint32_t indexed, exec_ispan ix, const fcp_slot_d *s, uint64_t q)
{
    __CPROVER_assert(indexed == (s->kind == FCP_SLOT_INDEXED), "INDEXED exactly when the slot is");
    if (!indexed) {
        return q;
    }
    const fcp_tab_d *t = &plan.tables[s->index];
    __CPROVER_assert(
        ix.len == t->len && q < ix.len &&
            ((index_count > 0u && ix.v == index_from[0].s.v && index_from[0].id == s->index) ||
             (index_count > 1u && ix.v == index_from[1].s.v && index_from[1].id == s->index)),
        "an entry of the slot's own table");
    const uint64_t e = ix.v[q];
    __CPROVER_assume(e < t->bound);
    return e;
}

uint64_t prove_elem_r(const exec_rslot *r, uint64_t q)
{
    return any_elem(r->indexed, r->ix, &the_op->src, q);
}

uint64_t prove_elem_w(const exec_wslot *w, uint64_t q)
{
    return any_elem(w->indexed, w->ix, &the_op->dst, q);
}

/* ROOTS. */
void prove_generic(exec_wspan *bk, const exec_wspan *ak, const exec_rspan *roots,
                   const fcp_slot_d *aux, uint32_t r)
{
    __CPROVER_assert(aux == &the_op->aux && r == the_op->radix && r == schema.e[2] && r >= 1u &&
                         r <= FCP_MAX_RADIX && aux->off + inner[2] < roots->len,
                     "a GENERIC DFT's roots are in its table");
    __CPROVER_assert(__CPROVER_r_ok(roots->re, 8u * roots->len) &&
                         __CPROVER_r_ok(roots->im, 8u * roots->len),
                     "the roots' arrays have their length");
    __CPROVER_assert(ak->len >= r && __CPROVER_r_ok(ak->re, 8u * r) &&
                         __CPROVER_r_ok(ak->im, 8u * r) && bk->len >= r &&
                         __CPROVER_w_ok(bk->re, 8u * r) && __CPROVER_w_ok(bk->im, 8u * r),
                     "the stage blocks hold an invocation");
    __CPROVER_assert(is_from(roots, 0, 1, the_op->aux.target) && same_w(ak, &stage[0]) &&
                         same_w(bk, &stage[1]),
                     "a GENERIC DFT goes from stage block A to B, with AUX's table");
    any_values(*bk);
    REACHED("a GENERIC DFT");
}

/* codelet_harness.c takes it from here: a run with room, (count - 1) * stride + (r - 1) * inner
 * below the length of each slot's arrays. A staged run is one invocation, on stage block A. */
int fcp_codelet_run(uint32_t radix, uint32_t tw, uint32_t inverse, uint32_t in_place,
                    const fcp_dft_run *run)
{
    const uint32_t staged = is_staged(the_op);
    const fcp_op_d *op = the_op;
    __CPROVER_assert(op->opcode == FCP_OP_DFT && radix == op->radix && tw == op->op_flags &&
                         schema.e[0] == radix && schema.e[1] == radix &&
                         schema.e[2] == (tw != 0u ? radix : 0u) && inverse <= 1u && in_place <= 1u,
                     "the run is of the op's own codelet");
    __CPROVER_assert((radix == 2u || radix == 3u || radix == 4u || radix == 5u || radix == 7u ||
                      radix == 8u || radix == 16u) &&
                         tw <= 2u,
                     "the run is one of the 84 that codelet_harness.c proves");
    __CPROVER_assert(run->count == (staged ? 1u : op->counts[0]) && run->count >= 1u &&
                         run->count <= FCP_MAX_FIELD && run->ys <= FCP_MAX_FIELD &&
                         run->yj <= FCP_MAX_FIELD && run->ylen <= UINT32_MAX &&
                         run->xs <= FCP_MAX_FIELD && run->xj <= FCP_MAX_FIELD &&
                         run->xlen <= UINT32_MAX && run->as <= FCP_MAX_FIELD &&
                         run->aj <= FCP_MAX_FIELD && run->alen <= UINT32_MAX,
                     "the run's fields are within O1's caps");
    if (staged) {
        __CPROVER_assert(in_place && run->yj == 1u && radix - 1u < run->ylen,
                         "a staged run has room in the stage block");
        __CPROVER_assert(tw == 0u || (run->aj == op->aux.inner && inner[2] < run->alen),
                         "a staged run has room in its twiddles");
        __CPROVER_assert(run->yr == stage[0].re && run->yi == stage[0].im &&
                             run->ylen == stage[0].len,
                         "a staged run is on stage block A");
        REACHED("a staged codelet");
    } else {
        __CPROVER_assert(in_place == same_place(&op->dst, &op->src),
                         "a run is in place exactly when SRC's elements are DST's");
        __CPROVER_assert(run->ys == op->dst.strides[0] && run->yj == op->dst.inner &&
                             batch[0] + inner[0] < run->ylen,
                         "a run has room in DST");
        __CPROVER_assert(in_place || (run->xs == op->src.strides[0] && run->xj == op->src.inner &&
                                      batch[1] + inner[1] < run->xlen),
                         "a run has room in SRC");
        __CPROVER_assert(tw == 0u || (run->as == op->aux.strides[0] && run->aj == op->aux.inner &&
                                      batch[2] + inner[2] < run->alen),
                         "a run has room in its twiddles");
        __CPROVER_assert(first[0] <= dst.len && run->ylen == dst.len - first[0] &&
                             run->yr == dst.re + first[0] && run->yi == dst.im + first[0],
                         "a run writes DST's arrays, from its invocation's address");
        const exec_rspan x = {.len = run->xlen, .re = run->xr, .im = run->xi};
        __CPROVER_assert(in_place || is_from(&x, first[1], 0, op->src.target),
                         "a run reads SRC's arrays, from its invocation's address");
        REACHED("a codelet");
    }
    const exec_rspan a = {.len = run->alen, .re = run->ar, .im = run->ai};
    __CPROVER_assert(tw == 0u || is_from(&a, first[2], 1, op->aux.target),
                     "a run's twiddles are AUX's table, from its invocation's address");
    __CPROVER_assert(__CPROVER_w_ok(run->yr, 8u * run->ylen) &&
                         __CPROVER_w_ok(run->yi, 8u * run->ylen),
                     "DST's arrays have the run's length");
    __CPROVER_assert(in_place || (__CPROVER_r_ok(run->xr, 8u * run->xlen) &&
                                  __CPROVER_r_ok(run->xi, 8u * run->xlen)),
                     "SRC's arrays have the run's length");
    __CPROVER_assert(tw == 0u || (__CPROVER_r_ok(run->ar, 8u * run->alen) &&
                                  __CPROVER_r_ok(run->ai, 8u * run->alen)),
                     "the twiddles' arrays have the run's length");
    any_values((exec_wspan){.len = run->ylen, .re = run->yr, .im = run->yi});
    return 1;
}

void harness(void)
{
    struct fcp_plan any_plan;
    fcp_op_d any_op;
    plan = any_plan;
    __CPROVER_assume(plan_ok(&plan));
    one = any_op;
    the_op = &one;
    dst = stage[0] = stage[1] = (exec_wspan){.len = 0, .re = NULL, .im = NULL};
    read_count = index_count = 0;
    for (uint32_t i = 0; i < 3u; ++i) {
        corner[i] = nondet_u64();
        batch[i] = nondet_u64();
        inner[i] = nondet_u64();
        __CPROVER_assume(corner[i] < UINT64_C(1) << 59 && batch[i] <= UINT64_C(1) << 56 &&
                         inner[i] <= UINT64_C(1) << 56);
    }
    __CPROVER_assume(op_ok(&plan, the_op, corner));
    __CPROVER_assume(class_of(the_op) == FCP_CBMC_CLASS);
    schema = load_schema_of(the_op->opcode, the_op->radix, the_op->op_flags);
    __CPROVER_assume(schema.aux == LOAD_AUX_NO || the_op->aux.off + inner[2] <= corner[2]);
    plan.exec_work_elems = plan.work_elems;
    if (is_staged(the_op) || nondet_u32()) { /* or another op of the plan is */
        plan.exec_work_elems += FCP_STAGE_ELEMS;
    }

    /* A call as TOP allows it. An op gets at its arrays by the functions that SPANS is about, and
     * not by these pointers: they have no element, so that an access would be reported. */
    const uint64_t work = nondet_u64();
    __CPROVER_assume(work >= plan.exec_work_elems);
    const uint32_t in_place = nondet_u32();
    const uint32_t no_work = work == 0u && nondet_u32();
    double *const out_re = doubles(0);
    double *const out_im = doubles(0);
    args = (exec_ctx){.pl = &plan,
                      .n = plan.n,
                      .in_re = in_place ? out_re : doubles(0),
                      .in_im = in_place ? out_im : doubles(0),
                      .out_re = out_re,
                      .out_im = out_im,
                      .work_elems = work,
                      .work_re = no_work ? NULL : doubles(0),
                      .work_im = no_work ? NULL : doubles(0)};
    const exec_ctx call = args;
    given = plan;
#if FCP_CBMC_CLASS == 1
    __CPROVER_assert(exec_dft_affine(&call, the_op) != 0u, "every DFT has its codelet");
#elif FCP_CBMC_CLASS == 2
    __CPROVER_assert(exec_dft_staged(&call, the_op) != 0u, "every DFT has its codelet");
#else
    exec_elementwise(&call, the_op);
#endif
    __CPROVER_assert(all_kept() && op_kept(&one, &any_op) && of_the_call(&call),
                     "an op changes nothing in the plan, itself or the call");
    __CPROVER_assert(reads_kept(), "an op writes nothing to the arrays that it reads");
    REACHED("the op has run");
}
#endif
