#!/usr/bin/env python3
"""Good-Thomas (prime-factor) FFT lowered into plan format v1 (docs/format.md).

The lowering on paper, with the rule-by-rule argument for every op, is
docs/lowerings/good-thomas.md. This file builds the same plans with tools/fmt_model.py and checks
them against the model's verifier and executor.

    python3 -I tools/lowerings/lower_goodthomas.py              the test; exit status 1 on failure
    python3 -I tools/lowerings/lower_goodthomas.py --show 3 5   print the plans for n1 = 3, n2 = 5

n = n1 * n2 with gcd(n1, n2) = 1 and 2 <= n1, n2 <= 64. Write CRT(a, b) = (e1 a + e2 b) mod n,
with e1 = n2 (n2^-1 mod n1) and e2 = n1 (n1^-1 mod n2), so CRT(a, b) is the k with k = a mod n1
and k = b mod n2. Then

    input  (Ruritanian)  x~[j1, j2] = x[(n2 j1 + n1 j2) mod n]
    output (CRT)         X[CRT(k1, k2)] = X~[k1, k2]

and X~ is the plain two-dimensional n1 x n2 DFT of x~, with no twiddles. Both maps are tables
indexed by the same address q = n2 a + b (a < n1, b < n2):

    R[q] = (n2 a + n1 b) mod n      INDEX_U32, bound n (a gather table: PERM is not needed)
    C[q] = CRT(a, b)                INDEX_U32, PERM (D2 needs PERM for an INDEXED DST)

Three lowerings, each two ops with W(P) = n (c(n1) + c(n2)), where c(r) = 1 for a codelet and
r for a generic DFT (r^2 element-steps per invocation, format section 5), so 2n when both
factors are codelets (good-thomas.md section 5):

    scratch  op 0 gathers through R into a SCRATCH of n elements, op 1 scatters through C into
             OUT. Valid with and without IN_PLACE. Fixed-radix codelets where they exist.
    direct   op 0 gathers through R and scatters through C into OUT; op 1 runs in place on OUT
             through C. No scratch. Not valid with IN_PLACE: A1 rejects op 0, and rightly, because
             it would read and write the shared memory through two different permutations.
    rotated  the CRT map on input as well as output. Then each factor's DFT becomes a "rotated"
             DFT, y_k = sum_j x_j zeta^(jk) with zeta = omega_r^u (u = n2^-1 mod n1 for the
             n1-point DFTs, n1^-1 mod n2 for the n2-point ones), run as the generic DFT with
             rotated AUX roots (a fixed codelet only when u = 1). Both ops use the one table C,
             so op 1 (and, with IN_PLACE, op 0 too) is in place. No scratch.

lower_gt_ct composes Good-Thomas with a two-pass Cooley-Tukey sub-plan for a factor n2 = P * Q
above 64 (for example n = 9 * 128): the gather fuses into the first op and the scatter into the
last, as docs/lowerings/good-thomas.md section 7 describes.
"""

import dataclasses
import math
import os
import sys

# tools/ holds fmt_model.py; this file is tools/lowerings/lower_goodthomas.py. With python -I the
# script's own directory is not on sys.path, so add tools/ explicitly.
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import fmt_model as fm  # noqa: E402  (the path must be set first)

FACTOR_MAX = fm.RADIX_MAX  # each factor is one direct DFT op, so at most 64
VARIANTS = ("scratch", "direct", "rotated")


# ---------------------------------------------------------------------------------------------
# Index maps

def crt_idempotents(n1, n2):
    """(e1, e2) with e1 = 1 mod n1, e1 = 0 mod n2, and e2 the other way round."""
    if math.gcd(n1, n2) != 1:
        raise ValueError(f"Good-Thomas needs coprime factors, got {n1} and {n2}")
    e1 = n2 * pow(n2, -1, n1)
    e2 = n1 * pow(n1, -1, n2)
    return e1, e2


def ruritanian_table(n1, n2):
    """R[n2 a + b] = (n2 a + n1 b) mod n: where x~[a, b] lives in IN."""
    n = n1 * n2
    return [(n2 * a + n1 * b) % n for a in range(n1) for b in range(n2)]


def crt_table(n1, n2):
    """C[n2 a + b] = CRT(a, b): where X~[a, b] goes in OUT. In 'rotated' it is also the input map,
    so cell (a, b) of the input grid is x[CRT(a, b)]."""
    n = n1 * n2
    e1, e2 = crt_idempotents(n1, n2)
    return [(e1 * a + e2 * b) % n for a in range(n1) for b in range(n2)]


# ---------------------------------------------------------------------------------------------
# Lowerings

def _dft(b, r, dst, src, counts, rotation=1):
    """One batched r-point DFT op with root omega_r^rotation. A fixed-radix codelet computes only
    the unrotated DFT, so it is used when one exists and rotation = 1 mod r; otherwise the generic
    DFT, whose AUX roots a_m = omega_r^(rotation m) define the transform (format section 3)."""
    if r in fm.FIXED_RADICES and rotation % r == 1:
        return b.dft(r, dst, src, counts)
    roots = b.complex_table([fm.omega(r, rotation * m, b.inverse) for m in range(r)])
    return b.generic_dft(r, dst, src, roots, counts)


def _check_factors(n1, n2):
    for f in (n1, n2):
        if not 2 <= f <= FACTOR_MAX:
            raise ValueError(f"factor {f} outside [2, {FACTOR_MAX}]: use lower_gt_ct")
    crt_idempotents(n1, n2)  # raises unless coprime


def lower_gt(n1, n2, inverse=False, in_place=False, variant="scratch"):
    """The Good-Thomas plan for n = n1 * n2 as an fmt_model.Builder.

    Op 0 does the n1-point DFTs down the columns of the n1 x n2 grid (one invocation per column
    j2, element index j1 -> k1) and op 1 the n2-point DFTs along the rows (one invocation per row
    k1, element index j2 -> k2). Every slot addresses grid cell (a, b) at q = n2 a + b: op 0 with
    strides [1] and inner n2, op 1 with strides [n2] and inner 1. The tables R and C and the
    SCRATCH all use that one layout, so a slot's table and its buffer agree cell by cell."""
    _check_factors(n1, n2)
    if variant not in VARIANTS:
        raise ValueError(f"variant {variant!r} not in {VARIANTS}")
    if variant == "direct" and in_place:
        raise ValueError("'direct' reads the input through R and writes OUT through C in one op; "
                         "with IN_PLACE both are buffer 1, and A1 rejects the two different "
                         "slots; use 'rotated'")
    n = n1 * n2
    b = fm.Builder(n, inverse=inverse, in_place=in_place)
    op0 = dict(inner=n2, strides=[1])  # q = n2 * (j1 or k1) + j2, one invocation per j2
    op1 = dict(inner=1, strides=[n2])  # q = n2 * k1 + (j2 or k2), one invocation per k1
    # With IN_PLACE the plan names the shared memory only as buffer 1 (format section 4: D3
    # rejects any slot on buffer 0), so op 0 reads the input there. Without it, op 0 reads IN.
    src0 = fm.OUT_ID if in_place else fm.IN_ID

    if variant == "scratch":
        s = b.scratch(n)
        t_r = b.index_table(ruritanian_table(n1, n2), bound=n)
        t_c = b.index_table(crt_table(n1, n2), perm=True)
        _dft(b, n1, dst=fm.aff(s, **op0), src=fm.idx(src0, t_r, **op0), counts=[n2])
        _dft(b, n2, dst=fm.idx(fm.OUT_ID, t_c, **op1), src=fm.aff(s, **op1), counts=[n1])
    elif variant == "direct":
        t_r = b.index_table(ruritanian_table(n1, n2), bound=n)
        t_c = b.index_table(crt_table(n1, n2), perm=True)
        # OUT itself is the intermediate grid: op 0 leaves cell (k1, j2) at OUT[C[n2 k1 + j2]],
        # where op 1 finds it through the same table position and overwrites it with X~[k1, k2].
        _dft(b, n1, dst=fm.idx(fm.OUT_ID, t_c, **op0), src=fm.idx(src0, t_r, **op0),
             counts=[n2])
        out_c = fm.idx(fm.OUT_ID, t_c, **op1)
        _dft(b, n2, dst=out_c, src=out_c, counts=[n1])  # identical slots: in place (A1)
    else:  # rotated
        t_c = b.index_table(crt_table(n1, n2), perm=True)
        u1, u2 = pow(n2, -1, n1), pow(n1, -1, n2)
        # With IN_PLACE, op 0's SRC and DST are byte-identical (buffer 1 through C): in place.
        _dft(b, n1, dst=fm.idx(fm.OUT_ID, t_c, **op0), src=fm.idx(src0, t_c, **op0),
             counts=[n2], rotation=u1)
        out_c = fm.idx(fm.OUT_ID, t_c, **op1)
        _dft(b, n2, dst=out_c, src=out_c, counts=[n1], rotation=u2)
    return b


def lower_gt_ct(n1, p, q, inverse=False, in_place=False):
    """Good-Thomas for n = n1 * n2 with n2 = p * q > 64 (coprime to n1), the n2-point DFTs done by
    a two-pass Cooley-Tukey (DIT) sub-plan batched over k1. With j2 = q ja + jb and k2 = ka + p kb:

        op 0  n1-point DFTs, gather through R          IN  -> S[n2 k1 + j2]
        op 1  p-point DFTs over ja, in place on S      S[n2 k1 + q ja + jb] -> S[n2 k1 + q ka + jb]
        op 2  q-point DFTs over jb with twiddles       S -> OUT[C[n2 k1 + ka + p kb]]
              omega_n2^(jb ka), scatter through C

    The scatter uses the same table C as lower_gt, because ka + p kb is the natural CT output
    order k2. A fixed q fuses the twiddles (TW_IN); a generic q cannot (format section 3: no TW
    flag with GENERIC), so an in-place CMUL on S comes first and op 2 becomes op 3.

    Loop order: op 1 and the CMUL are AFFINE on S, and the executor stages neither (op 1 unless p
    is generic), so their loop of stride 1 (jb) is dimension 0, as docs/plan.md section 3 asks
    (unit_stream). Op 0 has stride 1 already. Op 2 scatters through C, so the executor stages it
    and its loop order is free (good-thomas.md section 6.3, Batch stride)."""
    n2 = p * q
    if not (n2 > FACTOR_MAX and 2 <= n1 <= FACTOR_MAX and 2 <= p <= FACTOR_MAX
            and 2 <= q <= FACTOR_MAX):
        raise ValueError("lower_gt_ct is for n1, p, q <= 64 with p * q > 64")
    crt_idempotents(n1, n2)
    n = n1 * n2
    b = fm.Builder(n, inverse=inverse, in_place=in_place)
    s = b.scratch(n)
    t_r = b.index_table(ruritanian_table(n1, n2), bound=n)
    t_c = b.index_table(crt_table(n1, n2), perm=True)
    # GT stage 1, exactly as in lower_gt: with IN_PLACE the input is buffer 1.
    src0 = fm.OUT_ID if in_place else fm.IN_ID
    _dft(b, n1, dst=fm.aff(s, inner=n2, strides=[1]),
         src=fm.idx(src0, t_r, inner=n2, strides=[1]), counts=[n2])
    # CT pass 1: invocation (jb, k1), element ja at S[n2 k1 + q ja + jb]. Same slot both sides.
    # The loop of stride 1 (jb) comes first: dimension 0 is the innermost (unit_stream).
    pass1 = fm.aff(s, inner=q, strides=[1, n2])
    _dft(b, p, dst=pass1, src=pass1, counts=[q, n1])
    # Twiddles tw[q ka + jb] = omega_n2^(jb ka), shared by every k1 (stride 0 on that loop).
    tw = b.complex_table([fm.omega(n2, ka * jb, inverse) for ka in range(p) for jb in range(q)])
    out = fm.idx(fm.OUT_ID, t_c, inner=p, strides=[n2, 1])  # q = n2 k1 + ka + p kb
    src = fm.aff(s, inner=1, strides=[n2, q])  # invocation (k1, ka), element jb
    if q in fm.FIXED_RADICES:
        b.dft(q, dst=out, src=src, counts=[n1, p], tw="in",
              twiddles=fm.aff(tw, inner=1, strides=[0, q]))
    else:
        # One element per invocation (jb, ka, k1), at S[n2 k1 + q ka + jb]: stride 1 first.
        cell = fm.aff(s, strides=[1, q, n2])
        b.cmul(dst=cell, src=cell, aux=fm.aff(tw, strides=[1, q, 0]), counts=[q, p, n1])
        _dft(b, q, dst=out, src=src, counts=[n1, p])
    return b


# ---------------------------------------------------------------------------------------------
# Plan facts (format section 5 and the doc's tables)

def op_cost(r, rotation=1):
    """good-thomas.md section 5: a stage of r-point DFTs has n / r invocations, so it costs n
    element-steps as a codelet and n r as a generic DFT (r^2 per invocation, format section 5).
    Returns that multiple of n; a codelet is used only for an unrotated DFT, as in _dft."""
    return 1 if r in fm.FIXED_RADICES and rotation % r == 1 else r


def predicted_work(n1, n2, variant):
    """W(P) of a flat lowering, by good-thomas.md section 5: n (c(n1) + c(n2))."""
    u1, u2 = (pow(n2, -1, n1), pow(n1, -1, n2)) if variant == "rotated" else (1, 1)
    return n1 * n2 * (op_cost(n1, u1) + op_cost(n2, u2))


def predicted_work_gt_ct(n1, p, q):
    """W(P) of lower_gt_ct, by good-thomas.md section 7: the three DFT stages, plus the twiddle
    CMUL (n) when q has no codelet."""
    fused = q in fm.FIXED_RADICES
    return n1 * p * q * (op_cost(n1) + op_cost(p) + op_cost(q) + (0 if fused else 1))


def staged(op):
    """The executor stages this op one invocation at a time in contiguous blocks, so no codelet
    runs on its strides: a DFT that is GENERIC or has an INDEXED DST or SRC (core/load.c and
    core/exec.c; planner/validate.cpp's is_staged)."""
    return op.opcode == fm.OP_DFT and ((op.op_flags & fm.DFT_GENERIC) != 0
                                       or fm.SLOT_INDEXED in (op.dst.kind, op.src.kind))


def unit_stream(op):
    """docs/plan.md section 3 (Batch dimension): the innermost loop, dimension 0, has stride 1 on
    SRC or on DST, so a codelet vectorised over it has one unit-stride stream. An op without a
    loop and a staged op are exempt (decision D15; good-thomas.md, Batch stride). AUX never
    counts. This is planner/validate.cpp's has_unit_stream, the rule the C++ port is held to."""
    if op.ndims == 0 or staged(op):
        return True
    return any(s.kind != fm.SLOT_NONE and s.strides[0] == 1 for s in (op.src, op.dst))


def _slot_text(s, aux_is_table):
    """One slot as 'where off inner strides'; buffers are buf<id>, tables T<id>."""
    if s.kind == fm.SLOT_INDEXED:
        where = f"buf{s.target}[T{s.index}[q]]"
    elif aux_is_table:
        where = f"T{s.target}[q]"
    else:
        where = f"buf{s.target}[q]"
    return f"{where} off {s.off} inner {s.inner} strides {list(s.strides)}"


def describe(plan):
    """The op list and table list, one line each, as the doc writes them."""
    lines = [f"n {plan.n}  flags {plan.flags}  work_elems {plan.work_elems}  "
             f"buffers {len(plan.buffers)}  tables {len(plan.tables)}  ops {len(plan.ops)}  "
             f"W(P) {fm.plan_work(plan)}  blob {len(fm.encode(plan))} bytes"]
    for t, tab in enumerate(plan.tables):
        kind = "COMPLEX" if tab.kind == fm.TAB_COMPLEX else "INDEX_U32"
        perm = " PERM" if tab.flags & fm.TAB_PERM else ""
        head = tab.data[:8] if tab.kind == fm.TAB_INDEX_U32 else []
        more = " ..." if tab.kind == fm.TAB_INDEX_U32 and tab.len > 8 else ""
        lines.append(f"  T{t}: {kind}{perm} len {tab.len} bound {tab.bound} {head or ''}{more}")
    for k, op in enumerate(plan.ops):
        name = fm.OPCODE_NAMES[op.opcode]
        flags = {0: "", fm.DFT_GENERIC: " GENERIC", fm.DFT_TW_IN: " TW_IN",
                 fm.DFT_TW_OUT: " TW_OUT"}[op.op_flags]
        counts = list(op.counts[:op.ndims])
        lines.append(f"  op {k}: {name} r {op.radix}{flags} counts {counts}")
        aux_kind = fm.schema(op.opcode, op.radix, op.op_flags)[3]
        for label, s in (("DST", op.dst), ("SRC", op.src), ("AUX", op.aux)):
            if s.kind != fm.SLOT_NONE:
                is_table = label == "AUX" and aux_kind == fm.AUX_TABLE
                lines.append(f"        {label} {_slot_text(s, is_table)}")
    return "\n".join(lines)


# ---------------------------------------------------------------------------------------------
# Test

def coprime_splits(n):
    """Every ordered (n1, n2) with n1 * n2 = n, gcd 1 and both factors in [2, 64]."""
    return [(n1, n // n1) for n1 in range(2, FACTOR_MAX + 1)
            if n % n1 == 0 and 2 <= n // n1 <= FACTOR_MAX and math.gcd(n1, n // n1) == 1]


def eligible_lengths(n_max=1024):
    return [n for n in range(2, n_max + 1) if coprime_splits(n)]


REQUIRED = (15, 36, 112, 320, 144)  # 3*5, 4*9, 7*16, 5*64, 9*16


def sample_lengths(eligible, k=24):
    """The numerical sample: every eligible n <= 128 (cheap, and where small-factor edge cases
    live), the required n, the largest n, and k more spread log-uniformly over (128, 1024]."""
    chosen = {n for n in eligible if n <= 128} | set(REQUIRED) | {eligible[-1]}
    large = [n for n in eligible if n > 128]
    for i in range(k):
        target = 128 * (1024 / 128) ** ((i + 0.5) / k)
        free = [n for n in large if n not in chosen]
        chosen.add(min(free, key=lambda n: abs(n - target)))
    return sorted(chosen)


def _vec(n, seed):
    """A deterministic test vector with no structure the DFT could hide errors in."""
    return [complex(math.sin(1.0 + 2.3 * j + seed), math.cos(0.5 + 1.7 * j * j - seed))
            for j in range(n)]


MODES = (("scratch", False), ("scratch", True), ("direct", False), ("rotated", False),
         ("rotated", True))  # (variant, IN_PLACE): every combination the format accepts


def _mode_name(variant, in_place):
    return f"{variant}{'/IN_PLACE' if in_place else ''}"


class _Report:
    def __init__(self):
        self.ok = True

    def group(self, name, ok, info):
        self.ok = self.ok and ok
        print(f"{'PASS' if ok else 'FAIL'}  {name}: {info}")


def _test_verify_all(rep):
    """Every coprime split with n <= 1024, every mode, both directions: verify == OK, the encoding
    round-trips, and the op count, work_elems and W(P) are the documented ones."""
    eligible = eligible_lengths()
    splits = [s for n in eligible for s in coprime_splits(n)]
    for variant, in_place in MODES:
        bad, plans = [], 0
        for n1, n2 in splits:
            for inverse in (False, True):
                b = lower_gt(n1, n2, inverse, in_place, variant)
                blob = b.blob()
                status, detail = fm.verify(blob)
                plan = b.build()
                want_work = n1 * n2 if variant == "scratch" else 0
                facts = (len(plan.ops), plan.work_elems, fm.plan_work(plan))
                if (status != "OK" or fm.encode(fm.decode(blob)) != blob
                        or facts != (2, want_work, predicted_work(n1, n2, variant))
                        or not all(unit_stream(op) for op in plan.ops)):
                    bad.append((n1, n2, inverse, status, detail, facts))
                plans += 1
        rep.group(f"verify all splits, {_mode_name(variant, in_place)}", not bad,
                  f"{plans} plans ({len(splits)} splits of {len(eligible)} n, 2 directions), "
                  f"{len(bad)} failing{'' if not bad else ' e.g. ' + repr(bad[0])}")
    return eligible, splits


def _test_numeric(rep, eligible):
    """rel_err against dft_naive for every split of every sampled n, every mode, both
    directions. The reference is computed once per (n, direction)."""
    sample = sample_lengths(eligible)
    missing = [n for n in REQUIRED if n not in sample]
    worst = {m: (0.0, None) for m in MODES}
    plans = 0
    for n in sample:
        for inverse in (False, True):
            x = _vec(n, 0.25 if inverse else 0.0)
            ref = fm.dft_naive(x, inverse)
            for n1, n2 in coprime_splits(n):
                for mode in MODES:
                    b = lower_gt(n1, n2, inverse, mode[1], mode[0])
                    err = fm.rel_err(fm.execute(fm.decode(b.blob()), x), ref)
                    plans += 1
                    if err > worst[mode][0] or math.isnan(err):
                        worst[mode] = (err, (n1, n2, inverse))
    for mode in MODES:
        err, where = worst[mode]
        rep.group(f"rel_err < 1e-12, {_mode_name(*mode)}", err < 1e-12 and not missing,
                  f"max {err:.1e} (at n1, n2, inverse = {where})")
    rep.group("numeric sample", len(sample) >= 60 and not missing,
              f"{len(sample)} distinct n ({sample[0]}..{sample[-1]}), {plans} plans executed, "
              f"required {list(REQUIRED)} {'all in' if not missing else 'MISSING ' + str(missing)}")


def _test_composition(rep):
    """Good-Thomas with a Cooley-Tukey sub-plan for a factor above 64 (doc section 7)."""
    cases = ((9, 16, 8), (5, 8, 9), (3, 16, 16), (7, 4, 25))  # 9*128 fused TW; 5*72 needs CMUL
    worst, bad, info = 0.0, [], []
    for n1, p, q in cases:
        for inverse in (False, True):
            for in_place in (False, True):
                b = lower_gt_ct(n1, p, q, inverse, in_place)
                blob = b.blob()
                status, detail = fm.verify(blob)
                if status != "OK":
                    bad.append((n1, p, q, inverse, in_place, status, detail))
                    continue
                w = fm.plan_work(b.build())
                if w != predicted_work_gt_ct(n1, p, q):
                    bad.append((n1, p, q, inverse, in_place, "W(P)", w))
                no_unit = [k for k, op in enumerate(b.build().ops) if not unit_stream(op)]
                if no_unit:
                    bad.append((n1, p, q, inverse, in_place, "no unit stream in ops", no_unit))
                x = _vec(b.n, 0.5)
                err = fm.rel_err(fm.execute(fm.decode(blob), x), fm.dft_naive(x, inverse))
                worst = max(worst, err)
                if err >= 1e-12:
                    bad.append((n1, p, q, inverse, in_place, "rel_err", err))
        plan = lower_gt_ct(n1, p, q).build()
        info.append(f"{n1}*{p * q}: {len(plan.ops)} ops, W {fm.plan_work(plan)} = "
                    f"{fm.plan_work(plan) // plan.n}n")
    rep.group("GT + CT sub-plan (factor > 64)", not bad,
              f"max rel err {worst:.1e}; {'; '.join(info)}{'' if not bad else '; ' + repr(bad)}")


def _mutate(builder, edit):
    """A copy of the builder's plan with edit(plan) applied, as a blob."""
    plan = builder.build()
    plan.tables = [fm.Table(t.kind, t.flags, t.bound, list(t.data)) for t in plan.tables]
    plan.ops = [fm.Op(o.opcode, o.radix, o.op_flags, o.ndims, o.counts, o.dst, o.src, o.aux)
                for o in plan.ops]
    edit(plan)
    return fm.encode(plan)


def _test_negative(rep):
    """Planner bugs a lowering could plausibly make: each must be rejected by the expected rule.
    n = 15 = 3 * 5 unless stated; op and table numbers are those of lower_gt."""
    def with_slot(op_k, field, **changes):
        def edit(plan):
            op = plan.ops[op_k]
            setattr(op, field, dataclasses.replace(getattr(op, field), **changes))
        return edit

    def drop_op(k):
        def edit(plan):
            del plan.ops[k]
        return edit

    def unflag_perm(t):
        def edit(plan):
            plan.tables[t].flags = 0
        return edit

    def shorten_scratch(plan):
        plan.buffers[2] = fm.Buffer(fm.BUF_SCRATCH, plan.n - 1, 0)
        plan.work_elems = plan.n - 1

    def widen_bound(t):
        def edit(plan):
            plan.tables[t].bound = plan.n + 1
        return edit

    def one_fewer(k):
        def edit(plan):
            op = plan.ops[k]
            op.counts = (op.counts[0] - 1,) + tuple(op.counts[1:])
        return edit

    def second_perm(plan):
        # Op 1 of 'direct' reads through C but writes through a different PERM table C2 with the
        # same slot fields: not "exactly the same slot", so not an in-place op (format section 4).
        c = plan.tables[1]
        plan.tables.append(fm.Table(c.kind, c.flags, c.bound, list(reversed(c.data))))
        op = plan.ops[1]
        op.dst = dataclasses.replace(op.dst, index=len(plan.tables) - 1)

    sc, di = lower_gt(3, 5), lower_gt(3, 5, variant="direct")
    cases = (
        ("D2", "scatter table C not flagged PERM", sc, unflag_perm(1)),
        ("D1", "op 1 DST strides [4] for [5]: not a dense tiling", sc,
         with_slot(1, "dst", strides=(4, 0, 0, 0))),
        ("D2", "op 1 DST covers 10 of the 15 entries of C (counts 2)", sc, one_fewer(1)),
        ("D3", "op 1 scatters into IN", sc, with_slot(1, "dst", target=fm.IN_ID)),
        ("O3", "SCRATCH one element short", sc, shorten_scratch),
        ("O4", "gather table R with bound n + 1 over IN of n", sc, widen_bound(0)),
        ("I1", "op 0 dropped: op 1 reads a SCRATCH never written", sc, drop_op(0)),
        ("F1", "op 1 dropped: OUT never written", sc, drop_op(1)),
        ("A1", "direct, op 1 reads through C and writes through another PERM", di, second_perm),
    )
    bad = []
    for rule, name, builder, edit in cases:
        status, detail = fm.verify(_mutate(builder, edit))
        if status != rule:
            bad.append((rule, name, status, detail))
    # 'direct' with IN_PLACE: lower_gt refuses it, so build it by hand to show that A1 does too
    # (op 0 reads buffer 1 through R and writes it through C). Naming the input as buffer 0
    # instead is rejected by D3, because IN_PLACE names the shared memory only as buffer 1.
    hand = (("A1", "direct with IN_PLACE", fm.OUT_ID),
            ("D3", "direct with IN_PLACE, op 0 reading buffer 0", fm.IN_ID))
    for rule, name, src0 in hand:
        b = fm.Builder(15, in_place=True)
        t_r = b.index_table(ruritanian_table(3, 5), bound=15)
        t_c = b.index_table(crt_table(3, 5), perm=True)
        b.dft(3, dst=fm.idx(fm.OUT_ID, t_c, inner=5, strides=[1]),
              src=fm.idx(src0, t_r, inner=5, strides=[1]), counts=[5])
        b.dft(5, dst=fm.idx(fm.OUT_ID, t_c, inner=1, strides=[5]),
              src=fm.idx(fm.OUT_ID, t_c, inner=1, strides=[5]), counts=[3])
        status, detail = fm.verify(b.blob())
        if status != rule:
            bad.append((rule, name, status, detail))
    rep.group("negative controls (planner bugs -> expected rule)", not bad,
              f"{len(cases) + len(hand)} mutants, {len(bad)} not rejected as expected"
              f"{'' if not bad else ': ' + repr(bad)}")


def _test_null(rep):
    """Wrong-but-safe plans: they verify (values and permutations are opaque to the verifier),
    and the numerical test must catch them, or it has no teeth."""
    def swap_c(plan):
        c = plan.tables[1].data
        c[0], c[1] = c[1], c[0]  # still a permutation

    def identity_r(plan):
        plan.tables[0].data = list(range(plan.n))

    def unrotate(plan):
        # Replace every rotated root table by the plain roots of the same radix.
        for t in plan.tables:
            if t.kind == fm.TAB_COMPLEX:
                r = t.len
                t.data = [fm.omega(r, m) for m in range(r)]

    cases = (("C with two entries swapped", lower_gt(3, 5), swap_c),
             ("R replaced by the identity (plain row-column, no GT)", lower_gt(4, 9), identity_r),
             ("rotated with unrotated roots", lower_gt(9, 7, variant="rotated"), unrotate))
    lines, ok = [], True
    for name, builder, edit in cases:
        blob = _mutate(builder, edit)
        status, _ = fm.verify(blob)
        x = _vec(builder.n, 0.0)
        err = fm.rel_err(fm.execute(fm.decode(blob), x), fm.dft_naive(x))
        ok = ok and status == "OK" and err > 1e-3
        lines.append(f"{name}: {status}, rel err {err:.2f}")
    rep.group("null controls (verify OK, numerically wrong)", ok, "; ".join(lines))


def main(argv):
    if len(argv) == 3 and argv[0] == "--show":
        n1, n2 = int(argv[1]), int(argv[2])
        for variant, in_place in MODES:
            print(f"== {_mode_name(variant, in_place)}")
            print(describe(lower_gt(n1, n2, False, in_place, variant).build()))
        return 0
    if argv:
        print(__doc__)
        return 2
    rep = _Report()
    eligible, _ = _test_verify_all(rep)
    _test_numeric(rep, eligible)
    _test_composition(rep)
    _test_negative(rep)
    _test_null(rep)
    print(f"{'PASS' if rep.ok else 'FAIL'}  Good-Thomas lowering")
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
