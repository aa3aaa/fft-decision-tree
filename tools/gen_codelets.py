#!/usr/bin/env python3
"""Generate the core's fixed-radix DFT codelets.

A codelet computes one radix-r DFT per invocation, y_k = sum_j x'_j w^(jk) with w = exp(s*2*pi*i/r)
and s = -1 (forward) or +1 (inverse), for r in RADICES (docs/format.md section 3). The twiddled
forms multiply the inputs (TW_IN: x'_j = x_j a_j) or the outputs (TW_OUT: y_k a_k) by the AUX
elements a_j.

This file builds each codelet as straight-line real arithmetic: a small expression graph with
constant folding (multiplying by 0, +-1 and +-i costs nothing), sign tracking (a negation is never
an instruction) and common-subexpression elimination. Multiply-adds are explicit fmas, because
the core is compiled with -ffp-contract=off. Every constant is exact to the last bit: it is
computed with the decimal module and rounded once.

The graph is checked numerically against a naive DFT for every radix, direction and twiddle form
(--selftest), and its operation counts are emitted with the code, for the exact-count tests and the
cost model's kappa features (docs/plan.md section 3): in a comment on every function, and as the
table planner/codelet_counts.inc, which planner/counts.cpp includes for the executed op counts of
a plan (decision D4). --selftest also recounts every function body of the committed codelets.c from
its C text alone, sharing nothing with the graph, and checks that it agrees with the table.

    tools/gen_codelets.py              write core/codelets/codelets.{c,h} and
                                       planner/codelet_counts.inc
    tools/gen_codelets.py --check      exit 1 unless the committed files are byte for byte what
                                       this script writes
    tools/gen_codelets.py --selftest   check every codelet against a naive DFT, print op counts,
                                       and recount the bodies of core/codelets/codelets.c
"""

import cmath
import decimal
import os
import random
import re
import sys

RADICES = [2, 3, 4, 5, 7, 8, 16]
# How each composite radix is split by Cooley-Tukey (decimation in time): r = p * q.
SPLIT = {4: (2, 2), 8: (2, 4), 16: (4, 4)}
TW_NONE, TW_IN, TW_OUT = "none", "in", "out"

# ---- exact constants ---------------------------------------------------------------------

decimal.getcontext().prec = 60


def _dec_pi():
    # Machin's formula: pi = 16 atan(1/5) - 4 atan(1/239), each by its Taylor series.
    def atan_inv(x):
        x = decimal.Decimal(x)
        term = 1 / x
        total = term
        n = 1
        sign = -1
        x2 = x * x
        while True:
            term /= x2
            n += 2
            delta = term / n
            if delta < decimal.Decimal(10) ** -70:
                return total
            total += sign * delta
            sign = -sign

    return 16 * atan_inv(5) - 4 * atan_inv(239)


PI = _dec_pi()


def _dec_cos_sin(theta):
    """cos and sin of a Decimal angle, by Taylor series (|theta| <= 2 pi here)."""
    c = decimal.Decimal(0)
    s = decimal.Decimal(0)
    term = decimal.Decimal(1)  # theta^k / k!
    k = 0
    eps = decimal.Decimal(10) ** -70
    while True:
        if k % 4 == 0:
            c += term
        elif k % 4 == 1:
            s += term
        elif k % 4 == 2:
            c -= term
        else:
            s -= term
        k += 1
        term = term * theta / k
        if k > 8 and abs(term) < eps:
            return c, s


def root(e, r, sign):
    """w^e = exp(sign*2*pi*i*e/r) as a pair of correctly rounded doubles. Exact angles that are
    multiples of pi/2 give exact 0 and +-1."""
    e %= r
    if (4 * e) % r == 0:
        q = (4 * e) // r  # multiples of pi/2
        return [(1.0, 0.0), (0.0, float(sign)), (-1.0, 0.0), (0.0, float(-sign))][q]
    c, s = _dec_cos_sin(2 * PI * e / r)
    return float(c), float(sign * s)


# ---- the expression graph ----------------------------------------------------------------


class Real:
    """A real value: a named temporary with a sign flag, so negation is free."""

    __slots__ = ("name", "neg")

    def __init__(self, name, neg=False):
        self.name = name
        self.neg = neg

    def __neg__(self):
        return Real(self.name, not self.neg)


ZERO = None  # the real value 0, folded away


class Body:
    """Straight-line real arithmetic: statements (dst, op, operands) with CSE."""

    def __init__(self):
        self.stmts = []
        self.memo = {}
        self.counts = {"add": 0, "mul": 0, "fma": 0}
        self.n = 0

    def _emit(self, key, op, args):
        if key in self.memo:
            return self.memo[key]
        name = "t%d" % self.n
        self.n += 1
        self.stmts.append((name, op, args))
        self.counts["add" if op in ("add", "sub") else op] += 1
        self.memo[key] = name
        return name

    def add(self, a, b):
        if a is ZERO:
            return b
        if b is ZERO:
            return a
        if a.neg == b.neg:  # a + b, or -(a + b)
            x, y = sorted([a.name, b.name])
            return Real(self._emit(("add", x, y), "add", (x, y)), a.neg)
        if b.neg:  # a - b
            return Real(self._emit(("sub", a.name, b.name), "sub", (a.name, b.name)))
        return Real(self._emit(("sub", b.name, a.name), "sub", (b.name, a.name)))  # b - a

    def sub(self, a, b):
        return self.add(a, neg(b))

    def mul(self, a, c):
        """a * c for a real constant c."""
        if a is ZERO or c == 0.0:
            return ZERO
        if abs(c) == 1.0:
            return a if c > 0 else -a
        name = self._emit(("mul", a.name, abs(c)), "mul", (a.name, abs(c)))
        return Real(name, a.neg != (c < 0))

    def mulv(self, a, b):
        """a * b for two variables."""
        if a is ZERO or b is ZERO:
            return ZERO
        x, y = sorted([a.name, b.name])
        return Real(self._emit(("mulv", x, y), "mul", (x, y)), a.neg != b.neg)

    def fma(self, a, c, b):
        """a * c + b, where c is a real constant or a variable (Real)."""
        if isinstance(c, float):
            if a is ZERO or c == 0.0:
                return b
            if b is ZERO:
                return self.mul(a, c)
            if abs(c) == 1.0:
                return self.add(a if c > 0 else -a, b)
            prod_neg = a.neg != (c < 0)
            cval = abs(c)
        else:
            if a is ZERO or c is ZERO:
                return b
            if b is ZERO:
                return self.mulv(a, c)
            prod_neg = a.neg != c.neg
            cval = c.name
        # a*c + b == -( |a*c| - b ) when the product is negative, so the fma always has a positive
        # product and the sign moves to b and to the result.
        bneg = b.neg != prod_neg
        key = ("fma", a.name, cval, b.name, bneg)
        name = self._emit(key, "fma", (a.name, cval, b.name, bneg))
        return Real(name, prod_neg)


def neg(a):
    return ZERO if a is ZERO else -a


# Complex values are (re, im) pairs of Real (or ZERO).


def cadd(g, a, b):
    return (g.add(a[0], b[0]), g.add(a[1], b[1]))


def csub(g, a, b):
    return (g.sub(a[0], b[0]), g.sub(a[1], b[1]))


def times_i(a, sign):
    """(sign * i) * a, which costs nothing: i (x + iy) = -y + ix."""
    if sign > 0:
        return (neg(a[1]), a[0])
    return (a[1], neg(a[0]))


def cmul_const(g, a, w):
    """a * w for a complex constant w = (c, d)."""
    c, d = w
    if d == 0.0:
        return (g.mul(a[0], c), g.mul(a[1], c))
    if c == 0.0:  # a * (i d) = i (a d)
        return times_i((g.mul(a[0], abs(d)), g.mul(a[1], abs(d))), 1 if d > 0 else -1)
    if abs(c) == abs(d):  # w = c (1 +- i): two adds and two multiplies
        if (c > 0) == (d > 0):  # c (1 + i): (x - y) + i (x + y)
            t = (g.sub(a[0], a[1]), g.add(a[0], a[1]))
        else:  # c (1 - i): (x + y) + i (y - x)
            t = (g.add(a[0], a[1]), g.sub(a[1], a[0]))
        return (g.mul(t[0], c), g.mul(t[1], c))
    # (x + iy)(c + id) = (x c - y d) + i (x d + y c): two multiplies, two fmas.
    re = g.fma(a[0], c, neg(g.mul(a[1], d)))
    im = g.fma(a[0], d, g.mul(a[1], c))
    return (re, im)


def cmul_var(g, a, w):
    """a * w for a loaded complex value w."""
    re = g.fma(a[0], w[0], neg(g.mulv(a[1], w[1])))
    im = g.fma(a[0], w[1], g.mulv(a[1], w[0]))
    return (re, im)


def dft(g, x, sign):
    """The r-point DFT of the list x of complex values, as graph nodes."""
    r = len(x)
    if r == 1:
        return [x[0]]
    if r == 2:
        return [cadd(g, x[0], x[1]), csub(g, x[0], x[1])]
    if r in SPLIT:
        p, q = SPLIT[r]
        # n = n1 + p n2, k = k2 + q k1: q-point DFTs of each residue class, twiddles, p-point DFTs.
        inner = [dft(g, x[n1::p], sign) for n1 in range(p)]
        out = [None] * r
        for k2 in range(q):
            col = [cmul_const(g, inner[n1][k2], root(n1 * k2, r, sign)) for n1 in range(p)]
            res = dft(g, col, sign)
            for k1 in range(p):
                out[k2 + q * k1] = res[k1]
        return out
    # Odd prime: pair x_j with x_{r-j}. With u_j = x_j + x_{r-j} and v_j = x_j - x_{r-j},
    # y_k = x_0 + sum_j u_j cos(2 pi j k / r) + i s sum_j v_j sin(2 pi j k / r), and y_{r-k}
    # has the same sums with the sine part negated.
    h = (r - 1) // 2
    u = [None] + [cadd(g, x[j], x[r - j]) for j in range(1, h + 1)]
    v = [None] + [csub(g, x[j], x[r - j]) for j in range(1, h + 1)]
    out = [None] * r
    y0 = x[0]
    for j in range(1, h + 1):
        y0 = cadd(g, y0, u[j])
    out[0] = y0
    for k in range(1, h + 1):
        a = x[0]
        b = (ZERO, ZERO)
        for j in range(1, h + 1):
            c, s = root(j * k, r, 1)  # cos and +sin of 2 pi jk/r; the sign s enters via times_i
            a = (g.fma(u[j][0], c, a[0]), g.fma(u[j][1], c, a[1]))
            b = (g.fma(v[j][0], s, b[0]), g.fma(v[j][1], s, b[1]))
        ib = times_i(b, sign)
        out[k] = cadd(g, a, ib)
        out[r - k] = csub(g, a, ib)
    return out


def build(r, sign, tw):
    """The graph of one codelet: returns (body, outputs) with inputs xr{j}, xi{j} and, when
    twiddled, ar{j}, ai{j}."""
    g = Body()
    x = [(Real("xr%d" % j), Real("xi%d" % j)) for j in range(r)]
    a = [(Real("ar%d" % j), Real("ai%d" % j)) for j in range(r)]
    if tw == TW_IN:
        x = [cmul_var(g, x[j], a[j]) for j in range(r)]
    y = dft(g, x, sign)
    if tw == TW_OUT:
        y = [cmul_var(g, y[k], a[k]) for k in range(r)]
    return g, y


def prune(g, y):
    """Drop statements no output depends on, and recount the operations that remain."""
    live = set()
    for re, im in y:
        for v in (re, im):
            if v is not ZERO:
                live.add(v.name)
    kept = []
    for name, op, args in reversed(g.stmts):
        if name not in live:
            continue
        kept.append((name, op, args))
        for a in args:
            if isinstance(a, str):
                live.add(a)
    g.stmts = list(reversed(kept))
    g.counts = {"add": 0, "mul": 0, "fma": 0}
    for _, op, _ in g.stmts:
        g.counts["add" if op in ("add", "sub") else op] += 1
    return g, y


# ---- C emission --------------------------------------------------------------------------

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "..", "core", "codelets")
OUT_C = os.path.join(OUT_DIR, "codelets.c")
OUT_H = os.path.join(OUT_DIR, "codelets.h")
OUT_INC = os.path.join(HERE, "..", "planner", "codelet_counts.inc")
TWS = [TW_NONE, TW_IN, TW_OUT]
TW_ENUM = {TW_NONE: "FCP_TW_NONE", TW_IN: "FCP_TW_IN", TW_OUT: "FCP_TW_OUT"}
TW_BITS = {TW_NONE: 0, TW_IN: 1, TW_OUT: 2}  # the op_flags twiddle bits (docs/format.md section 3)
SIGNS = [-1, 1]


def c_const(v):
    """A double as an exact C hexadecimal literal, with its decimal value as a comment."""
    return "%s /* %r */" % (float.hex(v), v)


def c_expr(name, op, args):
    def operand(a):
        return a if isinstance(a, str) else c_const(a)

    if op == "add":
        return "%s + %s" % args
    if op == "sub":
        return "%s - %s" % args
    if op == "mul":
        return "%s * %s" % (args[0], operand(args[1]))
    if op == "fma":
        a, c, b, bneg = args
        return "__builtin_fma(%s, %s, %s%s)" % (a, operand(c), "-" if bneg else "", b)
    raise AssertionError(op)


def func_name(r, sign, tw, in_place):
    return "fcp_dft%d_%s_%s%s" % (r, "fwd" if sign < 0 else "inv", tw, "_ip" if in_place else "")


def loop_body(r, tw, g, y, xi, yi, ai, ind):
    """One invocation: load, compute, store. xi(j), yi(k), ai(j) give index expressions."""
    lines = []
    for j in range(r):
        lines.append("const double xr%d = xr[%s];" % (j, xi(j)))
        lines.append("const double xi%d = xi[%s];" % (j, xi(j)))
    if tw != TW_NONE:
        for j in range(r):
            lines.append("const double ar%d = ar[%s];" % (j, ai(j)))
            lines.append("const double ai%d = ai[%s];" % (j, ai(j)))
    for name, op, args in g.stmts:
        lines.append("const double %s = %s;" % (name, c_expr(name, op, args)))
    for k, (re, im) in enumerate(y):
        for arr, v in (("yr", re), ("yi", im)):
            src = "0.0" if v is ZERO else ("-" if v.neg else "") + v.name
            lines.append("%s[%s] = %s;" % (arr, yi(k), src))
    return [ind + s for s in lines]


def footprint(r, tw):
    """The codelet's footprint, read off the index expressions loop_body emits: for DST, SRC and
    AUX, (count, lowest, highest) offset in units of the slot's inner stride ((0, 0, 0) for no
    AUX). The same for both directions and both placements; an assertion checks that."""
    seen = set()
    for sign in (-1, 1):
        g, y = prune(*build(r, sign, tw))
        used = {"dst": set(), "src": set(), "aux": set()}

        def rec(kind):
            def f(j):
                used[kind].add(j)
                return "0"
            return f

        loop_body(r, tw, g, y, rec("src"), rec("dst"), rec("aux"), "")
        seen.add(tuple((len(used[k]), min(used[k], default=0), max(used[k], default=0))
                       for k in ("dst", "src", "aux")))
    assert len(seen) == 1, (r, tw, seen)
    return seen.pop()


def emit_function(r, sign, tw, in_place):
    g, y = prune(*build(r, sign, tw))
    name = func_name(r, sign, tw, in_place)
    out = []
    out.append(
        "/* r = %d, %s, twiddles %s%s: %d add, %d mul, %d fma. */"
        % (
            r,
            "forward" if sign < 0 else "inverse",
            tw,
            ", in place (DST and SRC are the same slot)" if in_place else "",
            g.counts["add"],
            g.counts["mul"],
            g.counts["fma"],
        )
    )
    out.append("static void %s(const fcp_dft_run *run)" % name)
    out.append("{")
    if in_place:
        # One array pair is both SRC and DST. Every invocation loads all its inputs before it
        # stores, and D1 makes invocations touch disjoint elements, so no restrict is needed.
        out.append("    double *const xr = run->yr;")
        out.append("    double *const xi = run->yi;")
        out.append("    double *const yr = run->yr;")
        out.append("    double *const yi = run->yi;")
    else:
        out.append("    double *const restrict yr = run->yr;")
        out.append("    double *const restrict yi = run->yi;")
        out.append("    const double *const restrict xr = run->xr;")
        out.append("    const double *const restrict xi = run->xi;")
    if tw != TW_NONE:
        out.append("    const double *const restrict ar = run->ar;")
        out.append("    const double *const restrict ai = run->ai;")
    out.append("    const uint64_t n = run->count;")
    out.append("    const uint64_t ys = run->ys, yj = run->yj;")
    if not in_place:
        out.append("    const uint64_t xs = run->xs, xj = run->xj;")
    if tw != TW_NONE:
        out.append("    const uint64_t as = run->as, aj = run->aj;")
    xs = "ys" if in_place else "xs"
    xj = "yj" if in_place else "xj"

    def general():
        return loop_body(
            r,
            tw,
            g,
            y,
            lambda j: "i * %s + %d * %s" % (xs, j, xj),
            lambda k: "i * ys + %d * yj" % k,
            lambda j: "i * as + %d * aj" % j,
            "        ",
        )

    if not in_place:
        # Unit-stride runs (the SIMD batch loop, docs/plan.md section 3) get their own loop with
        # the stride folded in, vectorised across invocations. Without the pragma clang
        # vectorises it only for r = 2, 3 and untwiddled 4: it cannot prove that the r store
        # streams yr[i + k*yj] of different invocations never meet, since yj is known only at
        # run time. They never do: D1 tiles DST densely, so with ys == 1 every (i, k) writes its
        # own element (yj == n), and A1 keeps SRC and the twiddle table apart from DST, so no
        # iteration reads what another writes. Radix 16 with output twiddles is left scalar: its
        # vectorised loop needs a 1088-byte stack frame, over the core's 1024-byte limit.
        vectorise = not (r == 16 and tw == TW_OUT)
        cases = [("1", "i")] if tw == TW_NONE else [("1", "i"), ("0", None)]
        for aval, aidx in cases:
            cond = "xs == 1 && ys == 1" + ("" if tw == TW_NONE else " && as == %s" % aval)
            out.append("    if (%s) {" % cond)
            if vectorise:
                out.append("#pragma clang loop vectorize(assume_safety) interleave_count(1)")
            out.append("        for (uint64_t i = 0; i < n; ++i) {")
            out += loop_body(
                r,
                tw,
                g,
                y,
                lambda j: "i + %d * xj" % j,
                lambda k: "i + %d * yj" % k,
                (lambda j: "i + %d * aj" % j) if aidx else (lambda j: "%d * aj" % j),
                "            ",
            )
            out.append("        }")
            out.append("        return;")
            out.append("    }")
    out.append("    for (uint64_t i = 0; i < n; ++i) {")
    out += general()
    out.append("    }")
    out.append("}")
    return out


# clang-format honours "clang-format off" only as a comment of its own, so it is not folded into
# the first comment.
HEADER_COMMENT = """/* Generated by tools/gen_codelets.py; do not edit. CI checks that it matches the generator. */
/* clang-format off */"""


def generate_h():
    lines = [HEADER_COMMENT, "#ifndef FCP_CODELETS_H", "#define FCP_CODELETS_H", ""]
    lines += [
        "#include <stdint.h>",
        "",
        '#include "fcp/annot.h"',
        "",
        "/* One run of a DFT op along its innermost loop: count invocations. Invocation i reads",
        " * x[i*xs + j*xj], multiplies by a[i*as + j*aj] when twiddled, and writes y[i*ys + k*yj],",
        " * for j, k < r. Every index has been bounds-checked by fcp_load (docs/format.md, O3).",
        " * ylen, xlen and alen are the elements each pointer may reach: with -fbounds-safety every",
        " * access is checked against them as well, and traps if it is out of range. */",
        "typedef struct fcp_dft_run {",
        "    uint64_t ylen;",
        "    uint64_t xlen;",
        "    uint64_t alen;",
        "    double *FCP_COUNTED_BY(ylen) yr;",
        "    double *FCP_COUNTED_BY(ylen) yi;",
        "    const double *FCP_COUNTED_BY(xlen) xr;",
        "    const double *FCP_COUNTED_BY(xlen) xi;",
        "    const double *FCP_COUNTED_BY(alen) ar;",
        "    const double *FCP_COUNTED_BY(alen) ai;",
        "    uint64_t count;",
        "    uint64_t ys, yj, xs, xj, as, aj;",
        "} fcp_dft_run;",
        "",
        "enum fcp_tw_kind { FCP_TW_NONE = 0, FCP_TW_IN = 1, FCP_TW_OUT = 2 };",
        "",
        "/* The fixed radices that have codelets, smallest first. */",
        "#define FCP_CODELET_RADICES(X) %s" % " ".join("X(%d)" % r for r in RADICES),
        "",
        "/* Every codelet's footprint, read off the offsets its generated code indexes, per",
        " * invocation and in units of the slot's inner stride: X(radix, tw, dst, src, aux), each",
        " * as count, lowest and highest offset ((0, 0, 0) for no AUX). It is the same for both",
        " * directions and for in place. fcp_load takes each DFT op's element counts from this",
        " * table, and fails to compile unless every footprint is {0, ..., count-1}, the form its",
        " * rules (O3, D1, A1) are written for. tests/codelet_test.cpp checks that every codelet",
        " * reads and writes exactly its footprint. */",
        "#define FCP_CODELET_FOOTPRINTS(X) %s" % " ".join(
            "X(%d, %s, %s)" % (r, TW_ENUM[tw], ", ".join("%d, %d, %d" % t for t in footprint(r, tw)))
            for r in RADICES for tw in (TW_NONE, TW_IN, TW_OUT)),
        "",
        "/* Runs the codelet for (radix, tw, inverse, in_place) and returns 1, or returns 0 when",
        " * there is none. In place means DST and SRC are the same slot (run->xr, xi unused). */",
        "int fcp_codelet_run(uint32_t radix, uint32_t tw, uint32_t inverse, uint32_t in_place,",
        "                    const fcp_dft_run *run);",
        "",
        "#endif /* FCP_CODELETS_H */",
    ]
    return "\n".join(lines) + "\n"


def generate_c():
    lines = [HEADER_COMMENT]
    lines += [
        "#ifndef FCP_CORE_CONFIG_H",
        '#error "core_config.h was not force-included: build the core through core/CMakeLists.txt"',
        "#endif",
        '#include "codelets.h"',
        "",
    ]
    for r in RADICES:
        for sign in SIGNS:
            for tw in TWS:
                for in_place in (False, True):
                    lines += emit_function(r, sign, tw, in_place)
                    lines.append("")
    lines.append(
        "int fcp_codelet_run(uint32_t radix, uint32_t tw, uint32_t inverse, uint32_t in_place,"
    )
    lines.append("                    const fcp_dft_run *run)")
    lines.append("{")
    lines.append("    /* A switch, never a function pointer: plan bytes select a case. Every argument is")
    lines.append("     * range-checked first, so no out-of-range value can alias another codelet's key. */")
    lines.append("    if (radix > 255u || tw > 2u || inverse > 1u || in_place > 1u) {")
    lines.append("        return 0;")
    lines.append("    }")
    lines.append("    const uint32_t key = (radix << 8) | (tw << 2) | (inverse << 1) | in_place;")
    lines.append("    switch (key) {")
    for r in RADICES:
        for sign in SIGNS:
            for tw in TWS:
                for in_place in (False, True):
                    key = (r << 8) | (TWS.index(tw) << 2) | ((1 if sign > 0 else 0) << 1) | (1 if in_place else 0)
                    lines.append("    case 0x%xu:" % key)
                    lines.append("        %s(run);" % func_name(r, sign, tw, in_place))
                    lines.append("        return 1;")
    lines.append("    default:")
    lines.append("        return 0;")
    lines.append("    }")
    lines.append("}")
    return "\n".join(lines) + "\n"


def counts_table():
    """{(r, tw, sign): (add, mul, fma)}: what one invocation of each codelet executes, read off its
    pruned graph, the one emit_function writes the code from. The in-place form runs the same
    statements."""
    out = {}
    for r in RADICES:
        for tw in TWS:
            for sign in SIGNS:
                g, _ = prune(*build(r, sign, tw))
                out[(r, tw, sign)] = (g.counts["add"], g.counts["mul"], g.counts["fma"])
    return out


def generate_inc():
    lines = [
        "// Generated by tools/gen_codelets.py; do not edit. CI checks that it matches the generator.",
        "//",
        "// What one invocation of each codelet in core/codelets/codelets.c executes, counted on the",
        "// graph its code is written from (the executed counts of decision D4): rows",
        "// X(radix, tw, inverse, add, mul, fma), tw the op_flags twiddle bits (0 none, 1 TW_IN,",
        "// 2 TW_OUT) and inverse 0 (forward) or 1. Radix by radix, then tw, then forward first. The",
        "// in-place form of a codelet runs the same statements, so it has no row of its own.",
        "// planner/counts.cpp includes this file, and tools/gen_codelets.py --selftest recounts",
        "// every function body of codelets.c from its C text and checks it against these rows.",
        "#define FCP_CODELET_COUNTS(X) \\",
    ]
    table = counts_table()
    rows = [
        "    X(%d, %d, %d, %d, %d, %d)"
        % ((r, TW_BITS[tw], 1 if sign > 0 else 0) + table[(r, tw, sign)])
        for r in RADICES
        for tw in TWS
        for sign in SIGNS
    ]
    lines += [row + " \\" for row in rows[:-1]] + [rows[-1]]
    return "\n".join(lines) + "\n"


def write_or_check(check):
    files = [(OUT_H, generate_h()), (OUT_C, generate_c()), (OUT_INC, generate_inc())]
    bad = 0
    for path, text in files:
        data = text.encode("ascii")
        if check:
            try:
                with open(path, "rb") as f:
                    if f.read() != data:
                        print("gen_codelets: %s differs from what tools/gen_codelets.py writes" % path)
                        bad = 1
            except OSError as e:
                print("gen_codelets: %s" % e, file=sys.stderr)
                bad = 1
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
    if check and not bad:
        print("ok   core/codelets and planner/codelet_counts.inc match their generator")
    return bad


# ---- numerical check ---------------------------------------------------------------------


def evaluate(g, y, env):
    """Run the graph on floats. env maps input names to values."""
    val = dict(env)

    def get(name, negflag=False):
        v = val[name]
        return -v if negflag else v

    for name, op, args in g.stmts:
        if op == "add":
            val[name] = get(args[0]) + get(args[1])
        elif op == "sub":
            val[name] = get(args[0]) - get(args[1])
        elif op == "mul":
            c = args[1] if isinstance(args[1], float) else get(args[1])
            val[name] = get(args[0]) * c
        elif op == "fma":
            c = args[1] if isinstance(args[1], float) else get(args[1])
            val[name] = get(args[0]) * c + get(args[2], args[3])
        else:
            raise AssertionError(op)

    def real(v):
        return 0.0 if v is ZERO else get(v.name, v.neg)

    return [complex(real(re), real(im)) for re, im in y]


# ---- lexical recount ---------------------------------------------------------------------
#
# The op counts again, from the committed C text alone: nothing below reads the graph, the
# statements or the emitters above. A function is its generated comment, its signature and its
# body; each loop over the invocations ("for (uint64_t i = 0; ...)") runs one invocation, and every
# loop of a function must count the same. In a loop body, subscripts are integer address
# arithmetic and comments are not code, so both are dropped; what is left must be names, numeric
# literals, ( ) , = and the operators + - *, and calls of __builtin_fma only. A binary + or - is an
# add, a * a mul, a call of __builtin_fma an fma, and a unary - a negation (not counted, as in the
# graph). Any other token fails the recount rather than going uncounted.
#
# Nothing else of a body may go unread. A function has one invocation loop per way it can run: an
# in-place function one (strided), an out-of-place untwiddled one two (unit stride, strided) and a
# twiddled one three (unit stride with the twiddle table's stride 1 or 0, strided). Every line
# outside those loops must be one of the forms of _OUTSIDE, none of which can do floating-point
# arithmetic: a pointer or a stride read from run, an integer test of the strides, the vectorise
# pragma, return, or a closing brace. A loop of another header, or any statement outside the loops,
# fails the recount.

_FUNC_RE = re.compile(
    r"^/\* r = (\d+), (forward|inverse), twiddles (none|in|out)[^:\n]*: "
    r"(\d+) add, (\d+) mul, (\d+) fma\. \*/\n"
    r"static void fcp_dft(\d+)_(fwd|inv)_(none|in|out)(_ip)?\(const fcp_dft_run \*run\)\n"
    r"\{\n(.*?)^\}\n",
    re.M | re.S,
)
_LOOP_HEAD = "for (uint64_t i = 0; i < n; ++i) {"
_OUTSIDE = [
    re.compile(p)
    for p in (
        r"",
        r"(?:const )?double \*const (?:restrict )?[a-z]+ = run->[a-z]+;",
        r"const uint64_t [a-z]+ = run->[a-z]+(?:, [a-z]+ = run->[a-z]+)*;",
        r"if \([a-z]+ == [01](?: && [a-z]+ == [01])*\) \{",
        r"#pragma clang loop vectorize\(assume_safety\) interleave_count\(1\)",
        r"return;",
        r"\}",
    )
]
_TOKEN_RE = re.compile(
    r"\s*(?:(0x[0-9a-fA-F]*\.?[0-9a-fA-F]*p[+-]?[0-9]+|[0-9]+\.[0-9]*(?:e[+-]?[0-9]+)?|[0-9]+)"
    r"|([A-Za-z_][A-Za-z_0-9]*)|(\S))"
)


def _split_body(body):
    """(loops, outside): the text inside the braces of each invocation loop of a function body,
    and the body with those loops, headers and braces included, cut out."""
    out = []
    outside = []
    last = 0
    at = body.find(_LOOP_HEAD)
    while at >= 0:
        start = at + len(_LOOP_HEAD)
        depth = 1
        k = start
        while depth:
            if k >= len(body):
                raise ValueError("an invocation loop is not closed")
            depth += {"{": 1, "}": -1}.get(body[k], 0)
            k += 1
        out.append(body[start : k - 1])
        outside.append(body[last:at])
        last = k
        at = body.find(_LOOP_HEAD, k)
    outside.append(body[last:])
    return out, "".join(outside)


def _check_outside(outside):
    """Raise ValueError unless every line outside the invocation loops has a form of _OUTSIDE."""
    for line in outside.split("\n"):
        if not any(rx.fullmatch(line.strip()) for rx in _OUTSIDE):
            raise ValueError("a line outside the invocation loops: %r" % line.strip())


def lexical_counts(loop):
    """(add, mul, fma) of one invocation loop body, read off its C text."""
    text = re.sub(r"/\*.*?\*/", " ", loop, flags=re.S)
    while True:
        stripped = re.sub(r"\[[^\[\]]*\]", "", text)
        if stripped == text:
            break
        text = stripped
    add = mul = fma = 0
    for stmt in text.split(";"):
        toks = []
        pos = 0
        while pos < len(stmt):
            m = _TOKEN_RE.match(stmt, pos)
            if m is None or m.end() == pos:  # only trailing white space is left
                if stmt[pos:].strip():
                    raise ValueError("cannot read %r" % stmt[pos:])
                break
            pos = m.end()
            num, name, punct = m.groups()
            toks.append(("num", num) if num else ("name", name) if name else ("punct", punct))
        operand = False  # whether the previous token ends an operand
        for i, (kind, val) in enumerate(toks):
            nxt = toks[i + 1][1] if i + 1 < len(toks) else None
            if kind == "name" and nxt == "(":
                if val != "__builtin_fma":
                    raise ValueError("a call of %s" % val)
                fma += 1
                operand = False
            elif kind in ("name", "num"):
                operand = True
            elif val in ("+", "-"):
                if operand:
                    add += 1
                elif val == "+":
                    raise ValueError("a unary +")
                operand = False
            elif val == "*":
                if not operand:
                    raise ValueError("a * with no left operand")
                mul += 1
                operand = False
            elif val == ")":
                operand = True
            elif val in ("(", ",", "="):
                operand = False
            else:
                raise ValueError("the token %r" % val)
    return add, mul, fma


def recount(path=OUT_C):
    """Check every function of the committed codelets.c against counts_table(): its loops, read by
    lexical_counts, and its comment. Returns 0 if all agree."""
    try:
        with open(path, encoding="ascii") as f:
            text = f.read()
    except (OSError, UnicodeDecodeError) as e:
        print("FAIL recount: %s" % e)
        return 1
    table = counts_table()
    seen = {}
    bad = 0
    for m in _FUNC_RE.finditer(text):
        r, direction, tw = int(m.group(1)), m.group(2), m.group(3)
        stated = tuple(int(m.group(k)) for k in (4, 5, 6))
        name = "fcp_dft%s_%s_%s%s" % (m.group(7), m.group(8), m.group(9), m.group(10) or "")
        sign = -1 if direction == "forward" else 1
        key = (r, tw, sign, bool(m.group(10)))
        if (int(m.group(7)), m.group(8), m.group(9)) != (r, "fwd" if sign < 0 else "inv", tw):
            print("FAIL recount: %s carries the comment of another codelet" % name)
            bad = 1
            continue
        try:
            bodies, outside = _split_body(m.group(11))
            _check_outside(outside)
            nloops = 1 if m.group(10) else 2 if tw == "none" else 3
            if len(bodies) != nloops:
                raise ValueError(
                    "%d invocation loops where its form has %d" % (len(bodies), nloops)
                )
            loops = [lexical_counts(body) for body in bodies]
        except ValueError as e:
            print("FAIL recount: %s: %s" % (name, e))
            bad = 1
            seen[key] = name
            continue
        want = table.get((r, tw, sign))
        if not loops or any(c != want for c in loops) or stated != want or key in seen:
            print(
                "FAIL recount: %s counts %s in its loops and %s in its comment, the generator %s%s"
                % (name, loops, stated, want, ", and appears twice" if key in seen else "")
            )
            bad = 1
        seen[key] = name
    expected = {(r, tw, sign, ip) for (r, tw, sign) in table for ip in (False, True)}
    for r, tw, sign, ip in sorted(expected - set(seen), key=str):
        print(
            "FAIL recount: no function for r=%d %s tw=%s%s"
            % (r, "fwd" if sign < 0 else "inv", tw, " in place" if ip else "")
        )
        bad = 1
    if not bad:
        print(
            "ok   recount: the %d functions of core/codelets/codelets.c execute the generator's"
            " counts" % len(seen)
        )
    return bad


def selftest():
    rng = random.Random(1)
    ok = True
    for r in RADICES:
        for sign in (-1, 1):
            for tw in (TW_NONE, TW_IN, TW_OUT):
                g, y = prune(*build(r, sign, tw))
                worst = 0.0
                for _ in range(20):
                    xs = [complex(rng.uniform(-1, 1), rng.uniform(-1, 1)) for _ in range(r)]
                    ws = [cmath.exp(1j * rng.uniform(0, 2 * cmath.pi)) for _ in range(r)]
                    env = {}
                    for j in range(r):
                        env["xr%d" % j], env["xi%d" % j] = xs[j].real, xs[j].imag
                        env["ar%d" % j], env["ai%d" % j] = ws[j].real, ws[j].imag
                    got = evaluate(g, y, env)
                    xin = [xs[j] * ws[j] for j in range(r)] if tw == TW_IN else xs
                    want = [
                        sum(xin[j] * cmath.exp(sign * 2j * cmath.pi * j * k / r) for j in range(r))
                        for k in range(r)
                    ]
                    if tw == TW_OUT:
                        want = [want[k] * ws[k] for k in range(r)]
                    err = max(abs(got[k] - want[k]) for k in range(r))
                    worst = max(worst, err / max(1.0, max(abs(w) for w in want)))
                good = worst < 1e-14
                ok = ok and good
                print(
                    "%s r=%-2d %-3s tw=%-4s add=%-3d mul=%-3d fma=%-3d err=%.1e"
                    % (
                        "ok  " if good else "FAIL",
                        r,
                        "fwd" if sign < 0 else "inv",
                        tw,
                        g.counts["add"],
                        g.counts["mul"],
                        g.counts["fma"],
                        worst,
                    )
                )
    bad = recount()
    return 0 if ok and not bad else 1


def main(argv):
    if argv[1:] == ["--selftest"]:
        return selftest()
    if argv[1:] == ["--check"]:
        return write_or_check(True)
    if not argv[1:]:
        return write_or_check(False)
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
