/* exec.c: fcp_execute, the executor of a loaded plan (docs/format.md sections 3 and 4).
 *
 * Every address it forms was bounded by fcp_load (O3: each slot's max corner is below its
 * target's length), so the arithmetic here cannot overflow and no access leaves the caller's
 * arrays. With -fbounds-safety each access is checked again against the spans below.
 *
 * Paths:
 *   - a fixed-radix DFT with AFFINE slots runs its codelet once per run of dimension 0
 *     (dimensions 3..1 are the outer loops);
 *   - a GENERIC DFT, or a DFT with an INDEXED slot, stages each invocation: SRC is gathered into
 *     stage block A, the codelet runs in place on A (GENERIC: the direct sum from A into block B),
 *     and the result is written or scattered to DST. The two 64-element blocks lie past the
 *     plan's SCRATCH in the work area (fcp_plan_work_elems counts them);
 *   - CMUL, COPY, ZERO, SUM and ADDB run element by element.
 * Each invocation reads all its SRC and AUX elements before it writes DST (format.md section 4).
 */
#ifndef FCP_CORE_CONFIG_H
#error "core_config.h was not force-included: build the core through core/CMakeLists.txt"
#endif
#include <stddef.h>
#include <stdint.h>

#include "codelets/codelets.h"
#include "fcp/fcp.h"
#include "plan.h"

typedef struct exec_ctx {
    const struct fcp_plan *pl;
    uint64_t n;
    const double *FCP_COUNTED_BY(n) in_re;
    const double *FCP_COUNTED_BY(n) in_im;
    double *FCP_COUNTED_BY(n) out_re;
    double *FCP_COUNTED_BY(n) out_im;
    uint64_t work_elems;
    double *FCP_COUNTED_BY(work_elems) work_re;
    double *FCP_COUNTED_BY(work_elems) work_im;
} exec_ctx;

/* A readable run of complex elements: a buffer, a COMPLEX table or a stage block. */
typedef struct exec_rspan {
    uint64_t len;
    const double *FCP_COUNTED_BY(len) re;
    const double *FCP_COUNTED_BY(len) im;
} exec_rspan;

/* A writable buffer or stage block. */
typedef struct exec_wspan {
    uint64_t len;
    double *FCP_COUNTED_BY(len) re;
    double *FCP_COUNTED_BY(len) im;
} exec_wspan;

typedef struct exec_ispan {
    uint64_t len;
    const uint32_t *FCP_COUNTED_BY(len) v;
} exec_ispan;

static exec_wspan exec_write_span(const exec_ctx *c, uint32_t id)
{
    if (id == FCP_BUF_OUT) {
        return (exec_wspan){.len = c->n, .re = c->out_re, .im = c->out_im};
    }
    const fcp_buf_d *b = &c->pl->buffers[id];
    return (exec_wspan){
        .len = b->len, .re = c->work_re + b->work_off, .im = c->work_im + b->work_off};
}

static exec_rspan exec_read_span(const exec_ctx *c, uint32_t id)
{
    if (id == FCP_BUF_IN) {
        return (exec_rspan){.len = c->n, .re = c->in_re, .im = c->in_im};
    }
    exec_wspan w = exec_write_span(c, id);
    return (exec_rspan){.len = w.len, .re = w.re, .im = w.im};
}

static exec_rspan exec_table_span(const exec_ctx *c, uint32_t t)
{
    const struct fcp_plan *pl = c->pl;
    const fcp_tab_d *e = &pl->tables[t];
    const double *re = (const double *)(pl->arena + pl->blob_off + e->data);
    return (exec_rspan){.len = e->len, .re = re, .im = re + e->len};
}

static exec_ispan exec_index_span(const exec_ctx *c, uint32_t t)
{
    const struct fcp_plan *pl = c->pl;
    const fcp_tab_d *e = &pl->tables[t];
    const uint32_t *v = (const uint32_t *)(pl->arena + pl->blob_off + e->data);
    return (exec_ispan){.len = e->len, .v = v};
}

/* Stage block 0 (A) or 1 (B), 64 elements each, past the plan's SCRATCH. */
static exec_wspan exec_stage(const exec_ctx *c, uint32_t block)
{
    uint64_t at = (uint64_t)c->pl->work_elems + (uint64_t)64u * block;
    return (exec_wspan){.len = 64, .re = c->work_re + at, .im = c->work_im + at};
}

/* An invocation (i0, i1, i2, i3). */
typedef struct exec_inv {
    uint64_t i[FCP_MAX_DIMS];
} exec_inv;

/* The address of element j of invocation v in slot s (format.md section 2.4). */
static uint64_t exec_addr(const fcp_slot_d *s, const exec_inv *v, uint64_t j)
{
    return s->off + v->i[0] * s->strides[0] + v->i[1] * s->strides[1] + v->i[2] * s->strides[2] +
           v->i[3] * s->strides[3] + j * s->inner;
}

/* A slot resolved for one op: its span, and its index table when INDEXED. */
typedef struct exec_rslot {
    exec_rspan s;
    exec_ispan ix;
    uint32_t indexed;
} exec_rslot;

typedef struct exec_wslot {
    exec_wspan s;
    exec_ispan ix;
    uint32_t indexed;
} exec_wslot;

static exec_rslot exec_resolve_read(const exec_ctx *c, const fcp_slot_d *s, uint32_t is_table)
{
    exec_rslot r;
    r.s = is_table ? exec_table_span(c, s->target) : exec_read_span(c, s->target);
    r.indexed = s->kind == FCP_SLOT_INDEXED;
    r.ix = r.indexed ? exec_index_span(c, s->index) : (exec_ispan){.len = 0, .v = 0};
    return r;
}

static exec_wslot exec_resolve_write(const exec_ctx *c, const fcp_slot_d *s)
{
    exec_wslot w;
    w.s = exec_write_span(c, s->target);
    w.indexed = s->kind == FCP_SLOT_INDEXED;
    w.ix = w.indexed ? exec_index_span(c, s->index) : (exec_ispan){.len = 0, .v = 0};
    return w;
}

static uint64_t exec_elem_r(const exec_rslot *r, uint64_t q)
{
    return r->indexed ? r->ix.v[q] : q;
}

static uint64_t exec_elem_w(const exec_wslot *w, uint64_t q)
{
    return w->indexed ? w->ix.v[q] : q;
}

/* ---- DFT ------------------------------------------------------------------------------- */

/* A fixed-radix DFT whose slots are all AFFINE: one codelet run per (i1, i2, i3). */
/* Returns 0 if the dispatcher found no codelet for an invocation (a core bug: fcp_load accepts
   only radices in FCP_CODELET_RADICES), so that fcp_execute fails instead of leaving DST
   unwritten. */
static uint32_t exec_dft_affine(const exec_ctx *c, const fcp_op_d *op)
{
    const uint32_t tw = op->op_flags & (FCP_DFT_TW_IN | FCP_DFT_TW_OUT);
    const uint32_t inverse = (c->pl->flags & FCP_PLAN_INVERSE) != 0u;
    const uint32_t in_place =
        op->dst.target == op->src.target && op->dst.off == op->src.off &&
        op->dst.inner == op->src.inner && op->dst.strides[0] == op->src.strides[0] &&
        op->dst.strides[1] == op->src.strides[1] && op->dst.strides[2] == op->src.strides[2] &&
        op->dst.strides[3] == op->src.strides[3];
    exec_wspan y = exec_write_span(c, op->dst.target);
    exec_rspan x = exec_read_span(c, op->src.target);
    exec_rspan a =
        tw != 0u ? exec_table_span(c, op->aux.target) : (exec_rspan){.len = 0, .re = 0, .im = 0};
    exec_inv iv = {{0, 0, 0, 0}};
    for (iv.i[3] = 0; iv.i[3] < op->counts[3]; ++iv.i[3]) {
        for (iv.i[2] = 0; iv.i[2] < op->counts[2]; ++iv.i[2]) {
            for (iv.i[1] = 0; iv.i[1] < op->counts[1]; ++iv.i[1]) {
                const uint64_t yo = exec_addr(&op->dst, &iv, 0);
                const uint64_t xo = exec_addr(&op->src, &iv, 0);
                const uint64_t ao = tw != 0u ? exec_addr(&op->aux, &iv, 0) : 0u;
                const fcp_dft_run run = {
                    .ylen = y.len - yo,
                    .xlen = x.len - xo,
                    .alen = tw != 0u ? a.len - ao : 0u,
                    .yr = y.re + yo,
                    .yi = y.im + yo,
                    .xr = x.re + xo,
                    .xi = x.im + xo,
                    .ar = tw != 0u ? a.re + ao : 0,
                    .ai = tw != 0u ? a.im + ao : 0,
                    .count = op->counts[0],
                    .ys = op->dst.strides[0],
                    .yj = op->dst.inner,
                    .xs = op->src.strides[0],
                    .xj = op->src.inner,
                    .as = tw != 0u ? op->aux.strides[0] : 0u,
                    .aj = tw != 0u ? op->aux.inner : 0u,
                };
                if (fcp_codelet_run(op->radix, tw, inverse, in_place, &run) == 0) {
                    return 0;
                }
            }
        }
    }
    return 1;
}

/* y_k = sum_j x_j a_((j k) mod r) from A into B, the AUX values used exactly as given. */
static void exec_generic(exec_wspan *bk, const exec_wspan *ak, const exec_rspan *roots,
                         const fcp_slot_d *aux, uint32_t r)
{
    for (uint64_t k = 0; k < r; ++k) {
        double sr = 0.0;
        double si = 0.0;
        uint64_t m = 0; /* (j k) mod r, stepped by k */
        for (uint64_t j = 0; j < r; ++j) {
            const uint64_t q = aux->off + m * aux->inner;
            const double wr = roots->re[q];
            const double wi = roots->im[q];
            const double xr = ak->re[j];
            const double xi = ak->im[j];
            sr += xr * wr - xi * wi;
            si += xr * wi + xi * wr;
            m += k;
            if (m >= r) {
                m -= r;
            }
        }
        bk->re[k] = sr;
        bk->im[k] = si;
    }
}

/* A GENERIC DFT, or one with an INDEXED slot: each invocation goes through the stage blocks. */
static uint32_t exec_dft_staged(const exec_ctx *c, const fcp_op_d *op)
{
    const uint32_t r = op->radix;
    const uint32_t generic = (op->op_flags & FCP_DFT_GENERIC) != 0u;
    const uint32_t tw = op->op_flags & (FCP_DFT_TW_IN | FCP_DFT_TW_OUT);
    const uint32_t inverse = (c->pl->flags & FCP_PLAN_INVERSE) != 0u;
    exec_wslot y = exec_resolve_write(c, &op->dst);
    exec_rslot x = exec_resolve_read(c, &op->src, 0);
    const uint32_t has_aux = generic || tw != 0u;
    exec_rspan a =
        has_aux ? exec_table_span(c, op->aux.target) : (exec_rspan){.len = 0, .re = 0, .im = 0};
    exec_wspan sa = exec_stage(c, 0);
    exec_wspan sb = exec_stage(c, 1);
    exec_inv iv = {{0, 0, 0, 0}};
    for (iv.i[3] = 0; iv.i[3] < op->counts[3]; ++iv.i[3]) {
        for (iv.i[2] = 0; iv.i[2] < op->counts[2]; ++iv.i[2]) {
            for (iv.i[1] = 0; iv.i[1] < op->counts[1]; ++iv.i[1]) {
                for (iv.i[0] = 0; iv.i[0] < op->counts[0]; ++iv.i[0]) {
                    for (uint64_t j = 0; j < r; ++j) {
                        const uint64_t e = exec_elem_r(&x, exec_addr(&op->src, &iv, j));
                        sa.re[j] = x.s.re[e];
                        sa.im[j] = x.s.im[e];
                    }
                    const exec_wspan *res = &sa;
                    if (generic) {
                        exec_generic(&sb, &sa, &a, &op->aux, r);
                        res = &sb;
                    } else {
                        /* In place on A: one invocation, unit inner stride. */
                        const uint64_t ao = tw != 0u ? exec_addr(&op->aux, &iv, 0) : 0u;
                        const fcp_dft_run run = {
                            .ylen = sa.len,
                            .xlen = sa.len,
                            .alen = tw != 0u ? a.len - ao : 0u,
                            .yr = sa.re,
                            .yi = sa.im,
                            .xr = sa.re,
                            .xi = sa.im,
                            .ar = tw != 0u ? a.re + ao : 0,
                            .ai = tw != 0u ? a.im + ao : 0,
                            .count = 1,
                            .ys = 0,
                            .yj = 1,
                            .xs = 0,
                            .xj = 1,
                            .as = 0,
                            .aj = tw != 0u ? op->aux.inner : 0u,
                        };
                        if (fcp_codelet_run(r, tw, inverse, 1, &run) == 0) {
                            return 0; /* as in exec_dft_affine */
                        }
                    }
                    for (uint64_t k = 0; k < r; ++k) {
                        const uint64_t e = exec_elem_w(&y, exec_addr(&op->dst, &iv, k));
                        y.s.re[e] = res->re[k];
                        y.s.im[e] = res->im[k];
                    }
                }
            }
        }
    }
    return 1;
}

/* ---- Element-wise ops ------------------------------------------------------------------ */

static void exec_elementwise(const exec_ctx *c, const fcp_op_d *op)
{
    exec_wslot y = exec_resolve_write(c, &op->dst);
    const uint32_t has_src = op->opcode != FCP_OP_ZERO;
    exec_rslot x = has_src ? exec_resolve_read(c, &op->src, 0)
                           : (exec_rslot){.s = {.len = 0, .re = 0, .im = 0},
                                          .ix = {.len = 0, .v = 0},
                                          .indexed = 0};
    const uint32_t aux_kind =
        op->opcode == FCP_OP_CMUL ? 1u : (op->opcode == FCP_OP_ADDB ? 2u : 0u);
    exec_rslot a = aux_kind != 0u ? exec_resolve_read(c, &op->aux, aux_kind == 1u)
                                  : (exec_rslot){.s = {.len = 0, .re = 0, .im = 0},
                                                 .ix = {.len = 0, .v = 0},
                                                 .indexed = 0};
    const uint32_t r = op->radix;
    exec_inv iv = {{0, 0, 0, 0}};
    for (iv.i[3] = 0; iv.i[3] < op->counts[3]; ++iv.i[3]) {
        for (iv.i[2] = 0; iv.i[2] < op->counts[2]; ++iv.i[2]) {
            for (iv.i[1] = 0; iv.i[1] < op->counts[1]; ++iv.i[1]) {
                for (iv.i[0] = 0; iv.i[0] < op->counts[0]; ++iv.i[0]) {
                    switch (op->opcode) {
                    case FCP_OP_CMUL: {
                        const uint64_t ex = exec_elem_r(&x, exec_addr(&op->src, &iv, 0));
                        const uint64_t ea = exec_addr(&op->aux, &iv, 0);
                        const double xr = x.s.re[ex];
                        const double xi = x.s.im[ex];
                        const double ar = a.s.re[ea];
                        const double ai = a.s.im[ea];
                        const uint64_t ey = exec_elem_w(&y, exec_addr(&op->dst, &iv, 0));
                        y.s.re[ey] = xr * ar - xi * ai;
                        y.s.im[ey] = xr * ai + xi * ar;
                        break;
                    }
                    case FCP_OP_COPY: {
                        const uint64_t ex = exec_elem_r(&x, exec_addr(&op->src, &iv, 0));
                        const double xr = x.s.re[ex];
                        const double xi = x.s.im[ex];
                        const uint64_t ey = exec_elem_w(&y, exec_addr(&op->dst, &iv, 0));
                        y.s.re[ey] = xr;
                        y.s.im[ey] = xi;
                        break;
                    }
                    case FCP_OP_ZERO: {
                        const uint64_t ey = exec_elem_w(&y, exec_addr(&op->dst, &iv, 0));
                        y.s.re[ey] = 0.0;
                        y.s.im[ey] = 0.0;
                        break;
                    }
                    case FCP_OP_SUM: {
                        double sr = 0.0;
                        double si = 0.0;
                        for (uint64_t j = 0; j < r; ++j) {
                            const uint64_t ex = exec_elem_r(&x, exec_addr(&op->src, &iv, j));
                            sr += x.s.re[ex];
                            si += x.s.im[ex];
                        }
                        const uint64_t ey = exec_elem_w(&y, exec_addr(&op->dst, &iv, 0));
                        y.s.re[ey] = sr;
                        y.s.im[ey] = si;
                        break;
                    }
                    case FCP_OP_ADDB: {
                        const uint64_t ea = exec_addr(&op->aux, &iv, 0);
                        const double br = a.s.re[ea];
                        const double bi = a.s.im[ea];
                        for (uint64_t j = 0; j < r; ++j) {
                            const uint64_t ex = exec_elem_r(&x, exec_addr(&op->src, &iv, j));
                            const double xr = x.s.re[ex];
                            const double xi = x.s.im[ex];
                            const uint64_t ey = exec_elem_w(&y, exec_addr(&op->dst, &iv, j));
                            y.s.re[ey] = xr + br;
                            y.s.im[ey] = xi + bi;
                        }
                        break;
                    }
                    default:
                        return; /* unreachable: only element-wise opcodes are passed in */
                    }
                }
            }
        }
    }
}

/* ---- Entry point ----------------------------------------------------------------------- */

/* [p, p + 8 len) and [q, q + 8 len') as integers; 1 if they share a byte or a bound overflows. */
static uint32_t exec_overlap(uintptr_t p, uint64_t plen, uintptr_t q, uint64_t qlen)
{
    uintptr_t pe = 0;
    uintptr_t qe = 0;
    if (__builtin_mul_overflow(plen, (uint64_t)8, &plen) ||
        __builtin_mul_overflow(qlen, (uint64_t)8, &qlen) || __builtin_add_overflow(p, plen, &pe) ||
        __builtin_add_overflow(q, qlen, &qe)) {
        return 1;
    }
    if (plen == 0 || qlen == 0) {
        return 0;
    }
    return p < qe && q < pe;
}

fcp_status fcp_execute(const fcp_plan *plan, uint64_t n, const double *FCP_COUNTED_BY(n) in_re,
                       const double *FCP_COUNTED_BY(n) in_im, double *FCP_COUNTED_BY(n) out_re,
                       double *FCP_COUNTED_BY(n) out_im, uint64_t work_elems,
                       double *FCP_COUNTED_BY(work_elems) work_re,
                       double *FCP_COUNTED_BY(work_elems) work_im)
{
    if (plan == NULL) {
        return FCP_E_NULL;
    }
    const struct fcp_plan *pl = plan;
    if (pl->tag != FCP_PLAN_TAG || pl->self != pl) {
        return FCP_E_EXEC_PLAN;
    }
    if (n != pl->n || work_elems < pl->exec_work_elems) {
        return FCP_E_EXEC_LENGTH;
    }
    if (in_re == NULL || in_im == NULL || out_re == NULL || out_im == NULL ||
        (work_elems != 0u && (work_re == NULL || work_im == NULL))) {
        return FCP_E_NULL;
    }
    const uintptr_t p[6] = {(uintptr_t)in_re,  (uintptr_t)in_im,   (uintptr_t)out_re,
                            (uintptr_t)out_im, (uintptr_t)work_re, (uintptr_t)work_im};
    for (uint32_t k = 0; k < 6u; ++k) {
        if (p[k] % 8u != 0u) {
            return FCP_E_EXEC_ALIGN;
        }
    }
    /* With IN_PLACE, in is out; without it, the overlap test below rejects in == out. */
    const uint32_t in_place = (pl->flags & FCP_PLAN_IN_PLACE) != 0u;
    if (in_place && (p[0] != p[2] || p[1] != p[3])) {
        return FCP_E_EXEC_ALIAS;
    }
    /* The arrays fcp_execute touches must be pairwise disjoint (with IN_PLACE, in is out). */
    const uint64_t w = pl->exec_work_elems;
    const uint64_t len[6] = {in_place ? 0u : n, in_place ? 0u : n, n, n, w, w};
    for (uint32_t a = 0; a < 6u; ++a) {
        for (uint32_t b = a + 1u; b < 6u; ++b) {
            if (exec_overlap(p[a], len[a], p[b], len[b])) {
                return FCP_E_EXEC_ALIAS;
            }
        }
    }
    const exec_ctx c = {.pl = pl,
                        .n = n,
                        .in_re = in_re,
                        .in_im = in_im,
                        .out_re = out_re,
                        .out_im = out_im,
                        .work_elems = work_elems,
                        .work_re = work_re,
                        .work_im = work_im};
    const fcp_op_d *ops = (const fcp_op_d *)(pl->arena + pl->ops_off);
    for (uint32_t k = 0; k < pl->n_ops; ++k) {
        const fcp_op_d *op = &ops[k];
        switch (op->opcode) {
        case FCP_OP_DFT:
            if ((op->op_flags & FCP_DFT_GENERIC) != 0u || op->dst.kind == FCP_SLOT_INDEXED ||
                op->src.kind == FCP_SLOT_INDEXED) {
                if (exec_dft_staged(&c, op) == 0u) {
                    return FCP_E_INTERNAL;
                }
            } else if (exec_dft_affine(&c, op) == 0u) {
                return FCP_E_INTERNAL;
            }
            break;
        case FCP_OP_CMUL:
        case FCP_OP_COPY:
        case FCP_OP_ZERO:
        case FCP_OP_SUM:
        case FCP_OP_ADDB:
            exec_elementwise(&c, op);
            break;
        default:
            return FCP_E_INTERNAL; /* fcp_load accepts no other opcode */
        }
    }
    return FCP_OK;
}
