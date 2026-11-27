#!/usr/bin/env python3
"""Bluestein (chirp-z) lowering into plan format v1, built and checked with tools/fmt_model.py.

docs/lowerings/bluestein.md is this file on paper: the math, every op's slots as formulas, the
tables, and the verifier argument for each op. The names below follow that document.

    build_bluestein(n, inverse=False, M=None, choice="smooth", in_place=False, inner="auto")
        -> (fmt_model.Builder, info)    the plan, and its sizes as the closed forms predict them
    choose_m(n, choice)                  "smooth": the smallest 7-smooth M >= 2n - 1
                                         "pow2":   the smallest power of two M >= 2n - 1
    describe(plan)                       the op list, one line per op

    python3 -I tools/lowerings/lower_bluestein.py            the test; exit status 1 on failure
    python3 -I tools/lowerings/lower_bluestein.py --show N   print the op list for one n

THE DIRECTION PROBLEM, AND HOW THIS LOWERING SOLVES IT WITHOUT A FORMAT CHANGE

A convolution needs a forward and an inverse length-M DFT, but format v1 gives every DFT op the
header's direction s (section 3). This lowering runs both length-M transforms in the header's
direction and uses F(F(z)) = M * R(z), where F is the length-M DFT of direction s and R is the
index reversal (R z)_k = z_{(-k) mod M}. The reversal is folded into the last op: the final CMUL
reads its SRC through an INDEX_U32 gather table rev[k] = (M - k) mod M. So every op keeps the
format's semantics as written, the two transforms share their twiddle (or root) tables, and the
cost is one gathered read per output element plus a 4n-byte table. Strides are unsigned, so no
AFFINE slot can read backwards, and some INDEXED slot is needed somewhere; the final CMUL is the
cheapest place (n elements, against M for the spectrum multiply).
"""

import math
import os
import random
import sys

# The model lives in tools/, one directory up. With python -I the script's own directory is not
# on sys.path, so add tools/ explicitly (relative to this file, so the repo can move).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
import fmt_model as fm  # noqa: E402  (the import must follow the path set-up)

from fmt_model import IN_ID, OUT_ID, aff, idx  # noqa: E402

GENERIC_MAX = fm.RADIX_MAX  # a generic DFT op handles a whole transform of length <= 64
SMOOTH_PRIMES = (2, 3, 5, 7)


# ---------------------------------------------------------------------------------------------
# Choosing M and the pass radices

def is_7smooth(m):
    for p in SMOOTH_PRIMES:
        while m % p == 0:
            m //= p
    return m == 1


def choose_m(n, choice):
    """The convolution length for a transform of length n. M >= 2n - 1 makes the cyclic
    convolution of length M equal the linear one on the n outputs that are kept."""
    need = 2 * n - 1
    if choice == "pow2":
        return 1 << (need - 1).bit_length()
    if choice == "smooth":
        m = need
        while not is_7smooth(m):
            m += 1
        return m
    raise ValueError(f"choice must be 'smooth' or 'pow2', not {choice!r}")


def stockham_radices(M):
    """Fixed radices whose product is M, largest first: as many 16s as the power of two allows,
    one 2, 4 or 8 for the rest of it, then the 7s, 5s and 3s. The planner would choose the order
    by cost; any order of fixed radices lowers the same way."""
    m, twos = M, 0
    while m % 2 == 0:
        m //= 2
        twos += 1
    radices = [16] * (twos // 4)
    if twos % 4:
        radices.append(1 << (twos % 4))
    for p in (7, 5, 3):
        while m % p == 0:
            radices.append(p)
            m //= p
    if m != 1:
        raise ValueError(f"M = {M} is not 7-smooth, so fixed-radix passes cannot factor it")
    return sorted(radices, reverse=True)


# ---------------------------------------------------------------------------------------------
# Table contents (planner side: these values are opaque to the verifier, format section 7)

def chirp(n, inverse):
    """The conjugate chirp c_j = exp(s*pi*i*j^2/n), j < n. j^2 is reduced mod 2n in exact integer
    arithmetic before the exponential, because exp(s*pi*i*e/n) has period 2n in e; reducing in
    floating point would lose about log2(n^2 / 2n) bits of the angle for large j."""
    return [fm.omega(2 * n, (j * j) % (2 * n), inverse) for j in range(n)]


def _fft_reference(z, inverse):
    """A mixed-radix recursive DFT (decimation in time), used only to compute the kernel
    spectrum. Every root comes from one exact table of omega_M^e, so its error is that of an FFT
    (about 1e-16 * log M), not of a naive O(M^2) sum, and it runs in O(M * sum of prime factors)."""
    M = len(z)
    roots = [fm.omega(M, e, inverse) for e in range(M)]

    def rec(xs):
        length = len(xs)
        if length == 1:
            return list(xs)
        p = next((q for q in range(2, length + 1) if length % q == 0))  # smallest prime factor
        q = length // p
        subs = [rec(xs[j1::p]) for j1 in range(p)]  # p DFTs of length q
        step = M // length  # omega_length^e = omega_M^(e * step)
        return [sum(subs[j1][k % q] * roots[(j1 * k * step) % M] for j1 in range(p))
                for k in range(length)]

    return rec(list(z))


def kernel_spectrum(n, M, inverse):
    """F(h) / M, where h is the chirp kernel b_m = conj(c_m) laid out cyclically: h_m = b_m for
    0 <= m < n, h_{M-m} = b_m for 1 <= m < n, and 0 in between. M >= 2n - 1 keeps the two runs
    apart (M - m >= M - n + 1 >= n). The 1/M of the inverse transform is folded in here, so the
    first and last CMUL can share one chirp table."""
    if M < 2 * n - 1:
        raise ValueError(f"M = {M} < 2n - 1 = {2 * n - 1}: the cyclic convolution would wrap")
    c = chirp(n, inverse)
    h = [0j] * M
    for m in range(n):
        h[m] = c[m].conjugate()
        if m:
            h[M - m] = c[m].conjugate()
    return [v / M for v in _fft_reference(h, inverse)]


# ---------------------------------------------------------------------------------------------
# The length-M transforms

class _InnerDFT:
    """How a length-M DFT of the plan's direction is emitted: one generic DFT op (M <= 64) or a
    Stockham sequence of fixed-radix passes. Its tables are created once, and both transforms of
    the convolution use them, because both run in the header's direction."""

    def __init__(self, b, M, kind):
        self.b, self.M, self.kind = b, M, kind
        if kind == "generic":
            self.radices = [M]
            self.roots = b.roots(M)  # omega_M^e of the plan's direction, as section 3 asks
        else:
            self.radices = stockham_radices(M)
            # Pass p (0-based) has l = r_0 ... r_{p-1}. Its TW_IN twiddle for input j of
            # invocation (b, a) is omega_{l r}^{j b}, stored at b * r + j. Pass 0 has l = 1,
            # where every twiddle is 1, so it has no table and no TW flag.
            self.twiddles, l = [], 1
            for r in self.radices:
                if l == 1:
                    self.twiddles.append(None)
                else:
                    self.twiddles.append(b.complex_table(
                        [fm.omega(l * r, j * bb, b.inverse) for bb in range(l) for j in range(r)]))
                l *= r

    @property
    def ops_per_transform(self):
        return len(self.radices)

    def emit(self, src, other):
        """Emit F of the M elements in buffer src, ping-ponging with buffer other. Returns the
        buffer that holds the result (src after an even number of passes, other after odd)."""
        b, M = self.b, self.M
        if self.kind == "generic":
            b.generic_dft(M, dst=aff(other, inner=1), src=aff(src, inner=1), roots=self.roots)
            return other
        cur, nxt, l = src, other, 1
        for r, tw in zip(self.radices, self.twiddles):
            m = M // (l * r)
            # Invocation (b, a), b < l, a < m: inputs A[b + l a + l m j], outputs
            # A'[b + l k + l r a] (docs/lowerings/bluestein.md section 4.3). Loops of count 1
            # (b when l = 1, a when m = 1) are dropped by the Builder, as canonical form needs.
            dst = aff(nxt, inner=l, strides=[1, l * r])
            source = aff(cur, inner=l * m, strides=[1, l])
            if tw is None:
                b.dft(r, dst, source, counts=[l, m])
            else:
                b.dft(r, dst, source, counts=[l, m], tw="in",
                      twiddles=aff(tw, inner=1, strides=[r, 0]))
            cur, nxt, l = nxt, cur, l * r
        return cur


# ---------------------------------------------------------------------------------------------
# The lowering

def build_bluestein(n, inverse=False, M=None, choice="smooth", in_place=False, inner="auto"):
    """The Bluestein plan for a length-n DFT. Returns (Builder, info), where info holds M, the
    pass radices, and the sizes predicted by the closed forms of bluestein.md section 6 (the test
    checks them against the encoded plan).

    M: the convolution length; None picks it with choose_m(n, choice). Any M >= 2n - 1 works if
       M <= 64 (generic DFT) or M is 7-smooth (Stockham passes).
    inner: "auto" (generic if M <= 64, else Stockham), "generic" or "stockham"."""
    if not 1 <= n <= fm.N_MAX:
        raise ValueError(f"n = {n} outside [1, 2^28]")
    if M is None:
        M = choose_m(n, choice)
    if M < 2 * n - 1:
        raise ValueError(f"M = {M} < 2n - 1 = {2 * n - 1}")
    if 2 * M > fm.WORK_MAX:  # two scratch buffers of M must fit work_elems <= 2^28 (H3)
        raise ValueError(f"M = {M}: the work area 2M exceeds 2^28")
    if inner == "auto":
        inner = "generic" if M <= GENERIC_MAX else "stockham"
    if M == 1:
        inner = "none"  # n = 1: the length-1 DFT is the identity and needs no op
    elif inner == "generic" and M > GENERIC_MAX:
        raise ValueError(f"a generic DFT op has radix <= {GENERIC_MAX}, M = {M}")

    b = fm.Builder(n, inverse=inverse, in_place=in_place)
    # Buffers: A (id 2) and B (id 3), M elements each, ping-pong for the transforms.
    buf_a = b.scratch(M)
    buf_b = b.scratch(M) if inner != "none" else None
    # Tables, in this order: t0 chirp, t1 kernel spectrum, t2 reversal gather, then the
    # transform's roots (generic) or its twiddles for passes 1..k-1 (Stockham).
    t_chirp = b.complex_table(chirp(n, inverse))
    t_kernel = b.complex_table(kernel_spectrum(n, M, inverse))
    # rev[k] = (M - k) mod M. bound = M, the whole buffer, so I1 asks that all of it is written.
    t_rev = b.index_table([(M - k) % M for k in range(n)], bound=M)
    dft = _InnerDFT(b, M, inner) if inner != "none" else None

    # Ops are numbered from 0, as in bluestein.md section 4 and in --show.
    # Op 0: A[j] = x_j * c_j for j < n. With IN_PLACE the plan names the shared memory only as
    # buffer 1 (format section 4: D3 rejects any slot on buffer 0), so op 0 reads x there.
    b.cmul(dst=aff(buf_a, strides=[1]), src=aff(OUT_ID if in_place else IN_ID, strides=[1]),
           aux=aff(t_chirp, strides=[1]), counts=[n])
    # Op 1: A[j] = 0 for n <= j < M, the zero padding of the convolution.
    if M > n:
        b.zero(dst=aff(buf_a, off=n, strides=[1]), counts=[M - n])
    # Ops 2 .. k+1: F(A) (the result lands in A or B).
    spectrum = dft.emit(buf_a, buf_b) if dft else buf_a
    # Op k+2: in place, spectrum *= F(h) / M.
    b.cmul(dst=aff(spectrum, strides=[1]), src=aff(spectrum, strides=[1]),
           aux=aff(t_kernel, strides=[1]), counts=[M])
    # Ops k+3 .. 2k+2: the second transform, in the same direction. Its result Z is R(y), the
    # reversed convolution (F(F(u)) = M R(u), and the 1/M is in the kernel table).
    other = buf_b if spectrum == buf_a else buf_a
    result = dft.emit(spectrum, other) if dft else spectrum
    # Op 2k+3: X_k = c_k * Z[(M - k) mod M], the gather undoing the reversal.
    b.cmul(dst=aff(OUT_ID, strides=[1]), src=idx(result, t_rev, strides=[1]),
           aux=aff(t_chirp, strides=[1]), counts=[n])

    k = dft.ops_per_transform if dft else 0
    # Table data: chirp 16n, kernel 16M, gather 4n padded to 8, then 16M of roots (generic) or
    # 16 L_p of twiddles for each Stockham pass p >= 1, where L_p = r_0 ... r_p.
    table_bytes = 16 * n + 16 * M + 4 * n + (-4 * n) % 8
    if inner == "generic":
        table_bytes += 16 * M
    elif inner == "stockham":
        prefix = 1
        for p, r in enumerate(dft.radices):
            prefix *= r
            if p >= 1:
                table_bytes += 16 * prefix
    info = {
        "n": n, "M": M, "inner": inner, "radices": dft.radices if dft else [], "k": k,
        # Closed forms (bluestein.md section 6).
        "n_ops": 3 + (1 if M > n else 0) + 2 * k,
        "work_elems": 2 * M if dft else M,
        "n_buffers": 4 if dft else 3,
        "n_tables": 3 + (0 if not dft else 1 if inner == "generic" else k - 1),
        # W(P): per transform k M for Stockham passes, M^2 for the generic DFT (M^2 per
        # invocation, format section 5), plus n, M - n, M and n for the CMULs and the ZERO.
        "W": 2 * ((M * M if inner == "generic" else k * M) + M) + n,
        "table_bytes": table_bytes,
        "result_buffer": result,
    }
    return b, info


# ---------------------------------------------------------------------------------------------
# Inspection

def work_of(plan):
    """W(P) of format section 5: the sum over ops of (product of counts) x max(DST, SRC
    elements per invocation)."""
    total = 0
    for op in plan.ops:
        e_dst, e_src, _, _ = fm.schema(op.opcode, op.radix, op.op_flags)
        total += math.prod(op.counts) * max(e_dst, e_src)
    return total


def _slot_text(s, ndims, table_target=False):
    """A slot as text; table_target: the target is a COMPLEX table (the AUX of DFT and CMUL)."""
    if s.kind == fm.SLOT_NONE:
        return "-"
    target = f"t{s.target}" if table_target else f"buffer {s.target}"
    kind = "AFFINE" if s.kind == fm.SLOT_AFFINE else f"INDEXED via t{s.index}"
    return (f"{kind} {target} off={s.off} inner={s.inner} "
            f"strides={list(s.strides[:ndims])}")


def describe(plan):
    """Four lines per op: opcode, radix, flags and counts, then its three slots."""
    flag_names = {0: "", fm.DFT_TW_IN: " TW_IN", fm.DFT_TW_OUT: " TW_OUT",
                  fm.DFT_GENERIC: " GENERIC"}
    lines = []
    for i, op in enumerate(plan.ops):
        lines.append(f"op {i:2}: {fm.OPCODE_NAMES[op.opcode]} r={op.radix}"
                     f"{flag_names[op.op_flags]} counts={list(op.counts[:op.ndims])}")
        lines.append(f"        DST {_slot_text(op.dst, op.ndims)}")
        lines.append(f"        SRC {_slot_text(op.src, op.ndims)}")
        lines.append(f"        AUX {_slot_text(op.aux, op.ndims, table_target=True)}")
    return "\n".join(lines)


# ---------------------------------------------------------------------------------------------
# Test

def _vector(n):
    rng = random.Random(1_000_003 * n + 17)
    return [complex(rng.uniform(-1, 1), rng.uniform(-1, 1)) for _ in range(n)]


_REFERENCE = {}


def _reference(n, inverse):
    """dft_naive of the test vector, cached because the forward and inverse groups and both M
    choices share it."""
    key = (n, inverse)
    if key not in _REFERENCE:
        _REFERENCE[key] = fm.dft_naive(_vector(n), inverse)
    return _REFERENCE[key]


def check_plan(n, inverse, **kw):
    """Build, verify, round-trip, execute and compare one plan. Returns (problems, err, info)."""
    b, info = build_bluestein(n, inverse=inverse, **kw)
    blob = b.blob()
    problems = []
    status, detail = fm.verify(blob)
    if status != "OK":
        return [f"verify -> {status} ({detail})"], math.inf, info
    plan = fm.decode(blob)  # run what the verifier parsed, not the builder's objects
    if fm.encode(plan) != blob:
        problems.append("encode(decode(blob)) != blob")
    # The closed forms of bluestein.md section 6 against the plan itself.
    got = {"n_ops": len(plan.ops), "work_elems": plan.work_elems,
           "n_buffers": len(plan.buffers), "n_tables": len(plan.tables), "W": work_of(plan),
           "table_bytes": len(blob) - (64 + 16 * len(plan.buffers) + 24 * len(plan.tables)
                                       + 128 * len(plan.ops))}
    for name, value in got.items():
        if value != info[name]:
            problems.append(f"{name} {value} != closed form {info[name]}")
    err = fm.rel_err(fm.execute(plan, _vector(n)), _reference(n, inverse))
    if not err < 1e-12:
        problems.append(f"rel err {err:.2e} >= 1e-12")
    return problems, err, info


def _group(label, cases, results):
    """Run (n, inverse, kwargs) cases and print one summary line."""
    worst, worst_n, failures, ms = 0.0, None, [], set()
    for n, inverse, kw in cases:
        problems, err, info = check_plan(n, inverse, **kw)
        ms.add(info["M"])
        if problems:
            failures.append((n, inverse, problems))
        if err > worst or worst_n is None:
            worst, worst_n = err, n
    ok = not failures
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {label}: {len(cases)} plans verify OK and round-trip, "
          f"closed forms match, max rel err {worst:.1e} (n = {worst_n}), M in "
          f"[{min(ms)}, {max(ms)}]")
    for n, inverse, problems in failures[:5]:
        print(f"      n = {n} {'inverse' if inverse else 'forward'}: {'; '.join(problems)}")


def _controls(results):
    """Negative controls: the test can see a broken plan, and the verifier sees what it should."""
    lines = []
    # 1. Without the ZERO op, the first transform reads padding that nothing wrote: I1.
    for n in (5, 17, 100):
        b, _ = build_bluestein(n)
        plan = b.build()
        plan.ops = [op for op in plan.ops if op.opcode != fm.OP_ZERO]
        status, detail = fm.verify(fm.encode(plan))
        lines.append((status == "I1", f"n = {n} without ZERO: verify -> {status} ({detail})"))
    # 2. Without the reversal (an AFFINE final read), the plan verifies but is numerically wrong:
    #    the gather is what turns F(F(.)) into a convolution, and section 7 does not check values.
    for n, choice in ((5, "smooth"), (17, "pow2"), (100, "smooth")):
        b, info = build_bluestein(n, choice=choice)
        plan = b.build()
        last = plan.ops[-1]
        last.src = aff(info["result_buffer"], strides=(1, 0, 0, 0))
        blob = fm.encode(plan)
        status, _ = fm.verify(blob)
        err = fm.rel_err(fm.execute(fm.decode(blob), _vector(n)), _reference(n, False))
        lines.append((status == "OK" and err > 0.1,
                      f"n = {n} ({choice}) with an AFFINE final read: verify -> {status}, "
                      f"rel err {err:.2f} (must be wrong)"))
    ok = all(good for good, _ in lines)
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  negative controls ({len(lines)}):")
    for good, text in lines:
        print(f"      {'ok ' if good else 'BAD'} {text}")


def _size_table():
    """The sizes of a few plans, from the closed forms (no execution)."""
    print("      n      choice  M      inner     radices         ops  work_elems  tables  "
          "table bytes  W(P)")
    for n in (2, 3, 17, 32, 33, 100, 300, 509, 1000, 1031, 2039):
        for choice in ("smooth", "pow2"):
            _, info = build_bluestein(n, choice=choice)
            radices = "x".join(str(r) for r in info["radices"]) if info["inner"] == "stockham" \
                else f"generic {info['M']}"
            print(f"      {n:<6} {choice:<7} {info['M']:<6} {info['inner']:<9} {radices:<15} "
                  f"{info['n_ops']:>3}  {info['work_elems']:>10}  {info['n_tables']:>6}  "
                  f"{info['table_bytes']:>11}  {info['W']}")


def _selftest():
    results = []
    small = range(2, 301)
    for inverse in (False, True):
        for choice in ("smooth", "pow2"):
            what = "smallest 7-smooth" if choice == "smooth" else "next power of two"
            _group(f"{'inverse' if inverse else 'forward'}, M = {what} >= 2n-1, n = 2..300",
                   [(n, inverse, {"choice": choice}) for n in small], results)
    big = (509, 1000, 1031, 2039)
    for inverse in (False, True):
        for choice in ("smooth", "pow2"):
            direction = "inverse" if inverse else "forward"
            _group(f"{direction}, {choice}, n in {{{', '.join(map(str, big))}}}",
                   [(n, inverse, {"choice": choice}) for n in big], results)
    # Extra coverage beyond the required groups.
    _group("n = 1 (M = 1, no DFT op), both directions and choices",
           [(1, inv, {"choice": c}) for inv in (False, True) for c in ("smooth", "pow2")],
           results)
    _group("IN_PLACE, n = 2..64, both directions, smooth",
           [(n, inv, {"in_place": True}) for inv in (False, True) for n in range(2, 65)],
           results)
    _group("Stockham passes forced for M <= 64, n = 2..32, both directions and choices",
           [(n, inv, {"choice": c, "inner": "stockham"}) for inv in (False, True)
            for c in ("smooth", "pow2") for n in range(2, 33)], results)
    _controls(results)
    print("      sizes (closed forms, checked against every plan above):")
    _size_table()
    ok = all(results)
    print(f"{'PASS' if ok else 'FAIL'}  {sum(results)}/{len(results)} groups")
    return 0 if ok else 1


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--show":
        builder, plan_info = build_bluestein(int(sys.argv[2]))
        print({k: v for k, v in plan_info.items() if k != "result_buffer"})
        print(describe(builder.build()))
        sys.exit(0)
    sys.exit(_selftest())
