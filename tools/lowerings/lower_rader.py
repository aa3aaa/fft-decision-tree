#!/usr/bin/env python3
"""Rader's algorithm for a prime length p, lowered into plan format v1 (docs/format.md).

The lowering on paper, with the rule-by-rule argument for every op, is docs/lowerings/rader.md.
This file builds the same plans with tools/fmt_model.py and checks them with the model's
verifier and executor, and checks the op counts, W(P) and scratch against rader.md section 8.

    python3 -I tools/lowerings/lower_rader.py                   the test; exit status 1 on failure
    python3 -I tools/lowerings/lower_rader.py --show 13 b       print the plan for p = 13, form (b)
    python3 -I tools/lowerings/lower_rader.py --show 13 a inv   ... form (a) with INVERSE

The math (rader.md section 2). g is a primitive root mod p, L = p - 1, s = -1 forward and +1
with INVERSE, w_n = exp(s 2 pi i / n). For t < L,

    X[g^t] = x[0] + D_t,   D_t = sum_{m<L} a_m h_{m+t},   a_m = x[g^m],   h_u = w_p^(g^u),

a cyclic correlation of length L (g^L = 1, so h has period L), and X[0] = x[0] + A_0 with
A_0 = sum_m a_m. The correlation is computed by two DFTs of length N2, both in the plan's own
direction, so no op ever needs the opposite direction:

    A = F(a'),   D = F(A . K),   K_k = (1/N2) sum_{u<N2} h'_u w_N2^(-u k),

where a' is a zero-padded to N2 and h' is h extended periodically to N2 (the periodic kernel).
Form (a) has N2 = L. Form (b) has N2 = M >= 2L - 1 = 2p - 3, so the index m + t <= 2L - 2 < M
never wraps and the first L outputs of the length-M correlation are the length-L ones. In both
forms A_0, the DC bin of the first DFT, is exactly sum_m a_m (the padding is zero), so X[0]
needs no SUM op.

The op list of one block (B vectors; B = 1 at the top level):

    form (b) only:  COPY   R[mu B + beta] = src[G[mu B + beta]]    gather through table G
                    ZERO   R[L B ..< M B]                          the zero padding
    T(N2)           V[k B + beta]       = A_k(beta)                first DFT (1 op, or Stockham)
    CMUL            C[k B + beta]       = V[k B + beta] K_k        the kernel spectrum
    T(N2)           V[B + t B + beta]   = D_t(beta)                second DFT, written behind A_0
    ADDB            out[P[i]]           = V[i] + x0(beta)          the one scatter, INDEXED PERM

The ADDB reads V[0 ..< p B], whose first block is A_0 (left there by the first DFT) and whose
rest is D_0..D_{L-1}, and writes all of OUT through P (P[beta] = position of X[0],
P[(1+t) B + beta] = position of X[g^t]). So D2's full-PERM rule costs nothing: the length-p
vector it needs is already assembled. In form (a) the first DFT reads its input directly through
G (an INDEXED SRC), so form (a) is four ops when L <= 64.

Inner transforms T(N): one DFT op when N <= 64 (the fixed codelet when N is 2, 3, 4, 5, 7, 8 or
16, else the generic DFT with AUX roots). Above 64, a Stockham DIT sequence written here
(rader.md section 6): fixed-radix passes with TW_IN twiddles; a generic-radix pass for a prime
factor 11..61 (first, where the twiddles are all 1; a later one needs an in-place CMUL, because
the format allows no TW flag with GENERIC); and, for a prime factor q > 64 of p - 1 (for
example 1030 = 2 * 5 * 103), a nested Rader block for q on B > 1 vectors at once, as pass 1.
That is why the block is written for B vectors. Form (a) has two limits, and the lowering raises
ValueError at either (rader.md section 1): a transform length with two prime factors above 64
(only pass 1 can be a nested block; the smallest such p is 11927, p - 1 = 2 * 67 * 89), and a
chain of more than 6 nesting levels (1 + 2 d SCRATCH buffers for d levels, and there are 14).
Batched data is element-major: element j of vector beta at off + j B + beta (batch stride 1).
A nested block's input may be virtual (the caller's gather table): its G is then composed with
that table, and its x0 values are gathered into V first (ADDB's AUX must be AFFINE).

Buffers: one SCRATCH buffer holds every level's V region (V is only touched by AFFINE slots),
and each nesting level has its own Ta and Tb (and R in form (b)), because INDEXED slots reach
from element 0 of their buffer. So a plan uses 1 + 2 d (+1) SCRATCH buffers for d levels; the
deepest chain below 4096 (2879 -> 1439 -> 719 -> 359 -> 179 -> 89) has d = 6, 13 of the 14.

Options: inverse (the INVERSE flag), in_place (the IN_PLACE flag: x[0] is copied to scratch
first, because ADDB's broadcast may not alias its DST), fuse (fold the kernel CMUL into the
second DFT's first pass as TW_IN, when that pass is fixed-radix), m (form (b)'s M, default the
smallest 7-smooth length >= 2p - 3) and child (the form of nested blocks, 'a' or 'b').
"""

import math
import os
import random
import sys
from dataclasses import dataclass

# tools/ holds fmt_model.py and this file is tools/lowerings/lower_rader.py. Under python -I the
# script's own directory is not on sys.path, so tools/ is added explicitly.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
import fmt_model as fm  # noqa: E402  (needs the sys.path line above)

RADIX_MAX = fm.RADIX_MAX  # the largest DFT one op can do (the generic DFT)
SMOOTH_PRIMES = (2, 3, 5, 7)  # the prime factors the fixed codelets cover


# ---------------------------------------------------------------------------------------------
# Number theory (planner side)

def factor(n):
    """The prime factors of n with multiplicity, ascending."""
    out, d = [], 2
    while d * d <= n:
        while n % d == 0:
            out.append(d)
            n //= d
        d += 1
    if n > 1:
        out.append(n)
    return out


def is_prime(n):
    return n >= 2 and factor(n) == [n]


def is_7_smooth(n):
    return n >= 1 and all(f in SMOOTH_PRIMES for f in factor(n))


def primitive_root(p):
    """The smallest generator of the multiplicative group mod the prime p."""
    divisors = set(factor(p - 1))
    for g in range(2, p):
        if all(pow(g, (p - 1) // d, p) != 1 for d in divisors):
            return g
    return 1  # p = 2: the group is trivial


def padded_length(p, power_of_two=False):
    """Form (b)'s default M: the smallest 7-smooth length (or power of two) >= 2p - 3."""
    m = max(2 * p - 3, 2)
    if power_of_two:
        return 1 << (m - 1).bit_length()
    while not is_7_smooth(m):
        m += 1
    return m


def stockham_passes(n):
    """The pass list of an n-point transform for n > 64: [(kind, radix)], kind 'rader' (a prime
    > 64, done by a nested Rader block), 'generic' (a prime 11..61) or 'fixed' (2, 3, 4, 5, 7, 8,
    16). The non-fixed passes go first: pass 1 has l = 1, so its twiddles are all 1, which is
    what both a nested block and a generic DFT (no TW flags) need."""
    fs = factor(n)
    big = sorted((f for f in fs if f > RADIX_MAX), reverse=True)
    generic = sorted((f for f in fs if 7 < f <= RADIX_MAX), reverse=True)
    twos = fs.count(2)
    fixed = [16] * (twos // 4) + ([2 ** (twos % 4)] if twos % 4 else [])
    fixed += [7] * fs.count(7) + [5] * fs.count(5) + [3] * fs.count(3)
    fixed.sort(reverse=True)
    return ([("rader", q) for q in big] + [("generic", r) for r in generic]
            + [("fixed", r) for r in fixed])


def _fft(v, inverse):
    """The planner's own DFT for precomputing kernel spectra: recursive mixed-radix DIT, with every
    root taken from omega() (exact reduction of the exponent mod n). Not part of any plan."""
    n = len(v)
    if n == 1:
        return list(v)
    w = [fm.omega(n, e, inverse) for e in range(n)]
    r = factor(n)[0]
    if r == n:  # prime: direct
        return [sum(v[j] * w[(j * k) % n] for j in range(n)) for k in range(n)]
    m = n // r
    subs = [_fft(v[s::r], inverse) for s in range(r)]  # subs[s] = DFT_m of x[r j + s]
    return [sum(subs[s][k % m] * w[(s * k) % n] for s in range(r)) for k in range(n)]


def kernel_spectrum(p, g, n2, inverse):
    """K_k = (1/n2) sum_u h'_u w_n2^(-u k), h'_u = w_p^(g^(u mod L)): the periodic kernel."""
    L = p - 1
    h = [fm.omega(p, pow(g, u % L, p), inverse) for u in range(n2)]
    return [v / n2 for v in _fft(h, not inverse)]  # the opposite direction, so w^(-u k)


# ---------------------------------------------------------------------------------------------
# The lowering

SCRATCH_MAX = fm.BUFFERS_MAX - 2  # buffers 2..15


@dataclass
class Region:
    """B vectors of one length, element-major: element j of vector beta is at off + j B + beta of
    buffer buf. With table set the region is virtual: element i is buf[table[i]], read through an
    INDEXED SRC (off is then 0, the table's own address space)."""
    buf: int
    off: int = 0
    table: int = None


class _Lowerer:
    """Emits the ops of one plan into a fmt_model.Builder.

    Buffers. All V regions (the assembled vectors) share one SCRATCH buffer, one region per
    nesting level, because V is only ever touched by AFFINE slots and no op writes V while it
    reads it. Every other scratch role is a buffer of its own, per (level, role): R (form (b)'s
    gather) and Ta, Tb (Stockham ping-pong, and the CMUL's output). Those are read or written by
    INDEXED slots in nested blocks, and an INDEXED slot always reaches from element 0 of its
    buffer (D2 writes [0, len); the hull is [0, bound)), so they cannot share. Level 0 is the
    top-level block and level d + 1 a block nested in a level-d transform. Sizes are only known
    at the end, so finish() lays the ranges out."""

    def __init__(self, builder, fuse, child):
        self.b = builder
        self.inverse = builder.inverse
        self.in_place = bool(builder.flags & fm.FLAG_IN_PLACE)
        self.fuse, self.child = fuse, child
        self.pool, self.need = {}, {}
        self.vregions, self.vend = {}, 0
        self.roots_cache, self.tw_cache, self.table_cache = {}, {}, {}
        self.entries = {}  # INDEX_U32 table id -> its entries, to compose gathers

    # -- resources -----------------------------------------------------------------------------
    def scratch(self, level, role, extent):
        key = (level, role)
        if key not in self.pool:
            if len(self.b.buffers) - 2 >= SCRATCH_MAX:
                raise ValueError(f"needs more than {SCRATCH_MAX} SCRATCH buffers "
                                 f"(at level {level}, role {role})")
            self.pool[key] = self.b.scratch(1)  # its real length is set by finish()
        buf = self.pool[key]
        self.need[buf] = max(self.need.get(buf, 0), extent)
        return buf

    def v_region(self, level, size):
        """(buffer, offset) of this level's V region in the shared V buffer. The blocks of one
        level all have the same q and B, so one region per level serves them in turn."""
        if level not in self.vregions:
            self.vregions[level] = (self.vend, size)
            self.vend += size
        off, have = self.vregions[level]
        assert size <= have
        return self.scratch(None, "V", self.vend), off

    def finish(self):
        """Give each SCRATCH buffer the length it needs, back to back in the work area."""
        off = 0
        for buf in range(2, len(self.b.buffers)):
            self.b.buffers[buf] = fm.Buffer(fm.BUF_SCRATCH, self.need[buf], off)
            off += self.need[buf]
        self.b.work_elems = off

    def roots(self, r):
        if r not in self.roots_cache:
            self.roots_cache[r] = self.b.roots(r)
        return self.roots_cache[r]

    def twiddles(self, l, r):
        """The TW table of a Stockham pass (l, r): entry b r + j is w_{l r}^(j b)."""
        if (l, r) not in self.tw_cache:
            self.tw_cache[(l, r)] = self.b.complex_table(
                [fm.omega(l * r, j * b, self.inverse) for b in range(l) for j in range(r)])
        return self.tw_cache[(l, r)]

    def index_table(self, entries, perm=False):
        """An INDEX_U32 table, shared with any earlier one of the same content: the nested blocks
        of the two transforms of one level have the same P, for example."""
        key = ("index", perm, tuple(entries))
        if key not in self.table_cache:
            self.table_cache[key] = self.b.index_table(entries, perm=perm)
            self.entries[self.table_cache[key]] = list(entries)
        return self.table_cache[key]

    def kernel(self, q, g, n2):
        key = ("kernel", q, n2)
        if key not in self.table_cache:
            self.table_cache[key] = self.b.complex_table(
                kernel_spectrum(q, g, n2, self.inverse))
        return self.table_cache[key]

    # -- the Rader block -----------------------------------------------------------------------
    def rader(self, level, q, B, src, out_buf, out_index, form, M=None):
        """B DFTs of the prime length q. Element j of vector beta is element j B + beta of the
        region src (real: src.buf[src.off + j B + beta]; virtual: src.buf[T[j B + beta]]), and
        element k goes to out_buf[out_index(beta, k)], which must be a bijection onto [0, q B)
        (D2: an INDEXED DST covers a whole PERM table, so it writes [0, q B) of out_buf)."""
        g, L = primitive_root(q), q - 1
        n2 = L if form == "a" else M

        def where(i):  # the buffer element that holds element i of src
            return self.entries[src.table][i] if src.table is not None else src.off + i

        # x0(beta) = element beta of src. ADDB broadcasts it, and its AUX must be AFFINE: a
        # virtual src is gathered into V's x0 cells first. With IN_PLACE the input is buffer 1,
        # the buffer the top-level ADDB writes, and A2 rejects an AUX there, so x0 is copied too.
        copy_x0 = src.table is not None or (level == 0 and self.in_place)
        cells = 1 if (level > 0 or self.in_place) else 0
        V, voff = self.v_region(level, (n2 + 1 + cells) * B)
        if copy_x0:
            x0_at = voff + (n2 + 1) * B
            if src.table is not None:
                x0_src = fm.idx(src.buf, src.table, strides=[1])
            else:
                x0_src = fm.aff(src.buf, src.off, strides=[1])
            self.b.copy(dst=fm.aff(V, x0_at, strides=[1]), src=x0_src, counts=[B])
            x0 = fm.aff(V, x0_at, strides=[1, 0])
        else:
            x0 = fm.aff(src.buf, src.off, strides=[1, 0])

        # G[mu B + beta] = the buffer element holding a_mu(beta) = x_{g^mu}(beta).
        G = self.index_table([where(pow(g, mu, q) * B + beta)
                              for mu in range(L) for beta in range(B)])
        if form == "a":
            dft1_src, dft1_temps = Region(src.buf, table=G), None  # read through G directly
        else:
            R = self.scratch(level, "R", n2 * B)
            self.b.copy(dst=fm.aff(R, 0, strides=[1]), src=fm.idx(src.buf, G, strides=[1]),
                        counts=[L * B])
            self.b.zero(dst=fm.aff(R, L * B, strides=[1]), counts=[(n2 - L) * B])
            dft1_src, dft1_temps = Region(R), ["R", "Ta"]  # R is dead once pass 1 has read it

        self.dft(level, n2, B, dft1_src, Region(V, voff), dft1_temps)  # V: A_k(beta)

        K = self.kernel(q, g, n2)
        if self.fuse and fusable(n2):  # pass 1 of the second DFT multiplies by K (TW_IN)
            temps2 = ["Ta", "R"] if form == "b" else ["Ta", "Tb"]
            self.dft(level, n2, B, Region(V, voff), Region(V, voff + B), temps2, kernel=K)
        else:
            C = self.scratch(level, "R" if form == "b" else "Ta", n2 * B)
            self.b.cmul(dst=fm.aff(C, 0, strides=[1, B]), src=fm.aff(V, voff, strides=[1, B]),
                        aux=fm.aff(K, 0, strides=[0, 1]), counts=[B, n2])
            temps2 = ["R", "Ta"] if form == "b" else ["Ta", "Tb"]
            self.dft(level, n2, B, Region(C), Region(V, voff + B), temps2)
        # V[voff ..< voff + B] = A_0 and V[voff + B + t B + beta] = D_t(beta): the vectors.

        perm = ([out_index(beta, 0) for beta in range(B)]
                + [out_index(beta, pow(g, t, q)) for t in range(L) for beta in range(B)])
        P = self.index_table(perm, perm=True)
        self.b.addb(1, dst=fm.idx(out_buf, P, strides=[1, B]),
                    src=fm.aff(V, voff, strides=[1, B]), aux=x0, counts=[B, q])

    # -- inner transforms ----------------------------------------------------------------------
    def dft(self, level, n, B, src, dst, temps=None, kernel=None):
        """B DFTs of length n in the plan's direction, src -> dst (element-major regions; src may
        be virtual). temps names the two scratch roles of this level the Stockham passes may
        write; an intermediate goes to the first one that is not the current input. kernel: a
        COMPLEX table of n values multiplied into the input by pass 1 (TW_IN), the fused form."""
        if n <= RADIX_MAX:
            assert kernel is None
            kind = "fixed" if n in fm.FIXED_RADICES else "generic"
            self.dft_pass(kind, n, 1, 1, B, src, dst, None)
            return
        temps = temps or ["Ta", "Tb"]
        passes = stockham_passes(n)
        cur, l = src, 1
        for i, (kind, r) in enumerate(passes):
            m = n // (l * r)
            if i == len(passes) - 1:
                out = dst
            else:
                role = next(t for t in temps if self.pool.get((level, t)) != cur.buf)
                out = Region(self.scratch(level, role, n * B))
            if kind == "rader":
                # A nested block of B m vectors of length r. Only pass 1 can be one (l = 1: no
                # twiddles), and it is never the last pass (n is even), so its output is a whole
                # temp buffer from element 0, as its INDEXED DST needs.
                if l != 1:
                    big = [q for k, q in passes if k == "rader"]
                    raise ValueError(f"transform length {n} has prime factors {big} above 64: "
                                     f"only pass 1 can be a nested Rader block, and a later one "
                                     f"would need its twiddles first, which is not written")
                assert i < len(passes) - 1 and out.off == 0 and kernel is None

                def out_index(beta, k, B=B, q=r):
                    c, a = beta % B, beta // B  # beta = c + B a
                    return (k + q * a) * B + c

                M = padded_length(r) if self.child == "b" else None
                self.rader(level + 1, r, B * m, cur, out.buf, out_index, self.child, M)
            else:
                aux = None
                if l > 1:
                    tw = self.twiddles(l, r)
                    if kind == "generic":
                        # The generic DFT takes no TW flag, so the twiddles are a CMUL, in place
                        # on the intermediate input (exactly the same slot: A1's in-place case).
                        # cur was written whole by the pass before. It may share a buffer with
                        # src (the third generic pass of T2, when C is Ta), but pass 1 has
                        # already consumed src, so the CMUL overwrites nothing still needed.
                        assert cur.table is None
                        x = fm.aff(cur.buf, cur.off, strides=[1, B, l * B, l * m * B])
                        self.b.cmul(dst=x, src=x, aux=fm.aff(tw, 0, strides=[0, r, 0, 1]),
                                    counts=[B, l, m, r])
                    else:
                        aux = fm.aff(tw, 0, 1, [0, r, 0])  # w_{lr}^(j b) at b r + j
                elif kernel is not None:
                    assert kind == "fixed"
                    aux = fm.aff(kernel, 0, m, [0, 0, 1])  # K at the input index a + m j
                self.dft_pass(kind, r, l, m, B, cur, out, aux)
            cur = out
            l *= r

    def dft_pass(self, kind, r, l, m, B, src, dst, aux):
        """One Stockham DIT pass (l, r, m) on B vectors, as one DFT op with loops (c, b, a):
        y_k = sum_j w_r^(j k) x'_j, x_j = src[(b + l a + l m j) B + c], y_k to
        dst[(b + l k + l r a) B + c], x'_j = x_j aux_j with TW_IN. With l = m = 1 this is the
        single-op transform."""
        counts = [B, l, m]
        s_strides, s_inner = [1, B, l * B], l * m * B
        d_strides, d_inner = [1, B, l * r * B], l * B
        if src.table is not None:
            s = fm.idx(src.buf, src.table, 0, s_inner, s_strides)
        else:
            s = fm.aff(src.buf, src.off, s_inner, s_strides)
        d = fm.aff(dst.buf, dst.off, d_inner, d_strides)
        if kind == "generic":
            assert aux is None
            self.b.generic_dft(r, d, s, self.roots(r), counts)
        else:
            self.b.dft(r, d, s, counts, tw="in" if aux is not None else None, twiddles=aux)


def lower_rader(p, form="a", inverse=False, in_place=False, fuse=False, m=None, child="a"):
    """The plan (a fmt_model.Builder) for the length-p DFT by Rader's algorithm, p an odd prime.
    form 'a': unpadded (correlation length p - 1); form 'b': padded to M (m, or the smallest
    7-smooth length >= 2p - 3). M must be 7-smooth (a power of two is), so form (b) never nests.
    child: the form of the nested blocks for prime factors of p - 1 above 64 (form (a) only)."""
    if not (is_prime(p) and p >= 3):
        raise ValueError(f"p = {p} is not an odd prime")
    if form not in ("a", "b") or child not in ("a", "b"):
        raise ValueError(f"form {form!r}, child {child!r}")
    M = None
    if form == "b":
        M = m if m is not None else padded_length(p)
        if M < 2 * p - 3 or not is_7_smooth(M):
            raise ValueError(f"M = {M}: needs M >= 2p - 3 = {2 * p - 3} and 7-smooth")
    builder = fm.Builder(p, inverse=inverse, in_place=in_place)
    lw = _Lowerer(builder, fuse, child)
    # With IN_PLACE the plan names the shared memory only as buffer 1 (format section 4: D3
    # rejects any slot on buffer 0), so the input is read there: op x and the gather through G.
    src = Region(fm.OUT_ID if in_place else fm.IN_ID)
    lw.rader(0, p, 1, src, fm.OUT_ID, lambda beta, k: k, form, M)
    lw.finish()
    return builder


# ---------------------------------------------------------------------------------------------
# The cost formulas of rader.md section 8, written separately from the emitter so that the test
# can check the emitted plans against them.

def has_nested_block(n):
    """An n-point inner transform contains a nested Rader block (a prime factor above 64)."""
    return n > RADIX_MAX and any(kind == "rader" for kind, _ in stockham_passes(n))


def fusable(n):
    """The kernel CMUL can be folded into the second transform (its pass 1 is fixed-radix)."""
    return n > RADIX_MAX and stockham_passes(n)[0][0] == "fixed"


def plan_work(plan):
    """W(P) of format section 5: sum over ops of prod(counts) x max(DST, SRC elements)."""
    total = 0
    for op in plan.ops:
        e_dst, e_src, _, _ = fm.schema(op.opcode, op.radix, op.op_flags)
        total += math.prod(op.counts) * max(e_dst, e_src)
    return total


def predict(q, form="a", M=None, fuse=False, in_place=False, child="a", B=1, virtual=False):
    """(ops, W(P)) of a Rader block for B vectors of the prime q, by rader.md section 8.
    virtual: the block's input is a gather through a table (then x0 is copied first)."""
    n2 = q - 1 if form == "a" else M
    ops, work = (1, B) if (in_place or virtual) else (0, 0)  # the x0 copy
    if form == "b":
        ops, work = ops + 2, work + n2 * B  # gather (L B) + zero ((M - L) B)
    o1, w1 = _predict_dft(n2, B, form == "a", fuse, child)
    o2, w2 = _predict_dft(n2, B, False, fuse, child)
    fused = fuse and fusable(n2)
    ops += o1 + o2 + (0 if fused else 1) + 1  # the CMUL, the ADDB
    work += w1 + w2 + (0 if fused else n2 * B) + q * B
    return ops, work


def _predict_dft(n, B, virtual, fuse, child):
    # A pass of radix r has (n / r) B invocations: n B element-steps for a codelet, n r B for a
    # generic DFT (r^2 per invocation, format section 5). n <= 64 is one such pass.
    if n <= RADIX_MAX:
        return 1, n * B if n in fm.FIXED_RADICES else n * n * B
    ops = work = 0
    l = 1
    for kind, r in stockham_passes(n):
        if kind == "rader":  # pass 1: it reads the transform's own input
            M = padded_length(r) if child == "b" else None
            o, w = predict(r, child, M, fuse, False, child, B * (n // r), virtual)
            ops, work = ops + o, work + w
        else:
            ops, work = ops + 1, work + (n * r * B if kind == "generic" else n * B)
            if kind == "generic" and l > 1:
                ops, work = ops + 1, work + n * B  # the twiddle CMUL
        l *= r
    return ops, work


def predict_scratch(p, form="a", M=None, fuse=False, in_place=False):
    """work_elems by rader.md section 8, for a plan with no nested block (else None)."""
    n2 = p - 1 if form == "a" else M
    if has_nested_block(n2):
        return None
    k = 1 if n2 <= RADIX_MAX else len(stockham_passes(n2))
    fused = fuse and fusable(n2)
    v = n2 + 1 + in_place
    if form == "a":
        if k == 1:
            return v + n2  # V and C = Ta
        return v + (n2 if fused and k == 2 else 2 * n2)  # Ta, and Tb unless fused with k = 2
    return v + (n2 if k == 1 else 2 * n2)  # R (= C), and Ta when k >= 2

# ---------------------------------------------------------------------------------------------
# Test

def _primes(lo, hi):
    return [n for n in range(lo, hi + 1) if is_prime(n)]


def _vector(n, seed):
    rnd = random.Random(seed)
    return [complex(rnd.uniform(-1, 1), rnd.uniform(-1, 1)) for _ in range(n)]


_REF = {}


def _reference(p, inverse):
    if (p, inverse) not in _REF:
        x = _vector(p, 1000 + p)
        _REF[(p, inverse)] = (x, fm.dft_naive(x, inverse))
    return _REF[(p, inverse)]


def check_plan(p, form, inverse=False, in_place=False, fuse=False, m=None, child="a"):
    """Build, verify, round-trip, run and cost one plan. Returns a dict, with 'fail' set to a
    reason when something is wrong."""
    M = (m or padded_length(p)) if form == "b" else None
    builder = lower_rader(p, form, inverse, in_place, fuse, M, child)
    blob = builder.blob()
    res = {"p": p, "form": form, "n2": M or p - 1, "fail": None}
    status, detail = fm.verify(blob)
    if status != "OK":
        res["fail"] = f"verify -> {status} ({detail})"
        return res
    plan = fm.decode(blob)
    if fm.encode(plan) != blob:
        res["fail"] = "encode(decode(blob)) != blob"
        return res
    x, want = _reference(p, inverse)
    res["err"] = fm.rel_err(fm.execute(plan, x), want)
    res["ops"], res["work"], res["scratch"] = len(plan.ops), plan_work(plan), plan.work_elems
    res["buffers"], res["tables"] = len(plan.buffers), len(plan.tables)
    res["nested"] = has_nested_block(p - 1 if form == "a" else M)
    want_ops, want_work = predict(p, form, M, fuse, in_place, child)
    want_scratch = predict_scratch(p, form, M, fuse, in_place)
    if res["err"] >= 1e-12:
        res["fail"] = f"rel err {res['err']:.2e}"
    elif (res["ops"], res["work"]) != (want_ops, want_work):
        res["fail"] = f"ops/W {res['ops']}/{res['work']}, formula {want_ops}/{want_work}"
    elif want_scratch is not None and res["scratch"] != want_scratch:
        res["fail"] = f"work_elems {res['scratch']}, formula {want_scratch}"
    return res


def _run_group(name, cases):
    """cases: (p, form, kwargs). Prints one summary line; returns True when all pass."""
    results = [check_plan(p, form, **kw) for p, form, kw in cases]
    bad = [r for r in results if r["fail"]]
    good = [r for r in results if not r["fail"]]
    worst = max((r["err"] for r in good), default=0.0)
    ops = [r["ops"] for r in good] or [0]
    buffers = max((r["buffers"] for r in good), default=0)
    nested = sum(r["nested"] for r in good)
    ps = sorted({r["p"] for r in results})
    span = f"p {ps[0]}..{ps[-1]}" if len(ps) > 2 else "p " + ", ".join(map(str, ps))
    print(f"{'PASS' if not bad else 'FAIL'}  {name}: {len(good)}/{len(results)} plans ({span}), "
          f"max rel err {worst:.1e}, ops {min(ops)}..{max(ops)}, buffers <= {buffers}, "
          f"{nested} nested")
    for r in bad[:5]:
        print(f"      p = {r['p']} form {r['form']}: {r['fail']}")
    return not bad


def _negative_controls():
    """Planted bugs, to show the checks above can fail: each must be caught by the named rule, or
    (a wrong table value, which the verifier never reads, format section 7) by the error check."""
    def mutate(p, form, how):
        builder = lower_rader(p, form)
        plan = builder.build()
        if how == "P not PERM":  # the scatter table loses its PERM flag
            perm = next(t for t in plan.tables if t.flags & fm.TAB_PERM)
            perm.flags = 0
        elif how == "CMUL dropped":  # the second DFT then reads a scratch nothing wrote
            plan.ops = [op for op in plan.ops if op.opcode != fm.OP_CMUL]
        elif how == "D written over A_0":  # the second DFT writes from V[0], not V[1]
            plan.ops[-2].dst.off = 0
        elif how == "kernel of the other direction":
            n2 = p - 1 if form == "a" else padded_length(p)
            right = kernel_spectrum(p, primitive_root(p), n2, False)
            table = next(t for t in plan.tables if t.kind == fm.TAB_COMPLEX and t.data == right)
            table.data = kernel_spectrum(p, primitive_root(p), n2, True)
        return plan

    # In form (b) the CMUL's output C is R, which still holds the gathered input, so dropping
    # the CMUL leaves a plan that only reads written memory: it is safe and wrong, not rejected.
    cases = [(13, "a", "P not PERM", "D2"), (97, "b", "P not PERM", "D2"),
             (13, "a", "CMUL dropped", "I1"), (97, "b", "CMUL dropped", "error"),
             (13, "a", "D written over A_0", "I1"), (257, "a", "D written over A_0", "I1"),
             (13, "a", "kernel of the other direction", "error"),
             (97, "b", "kernel of the other direction", "error")]
    caught = []
    for p, form, how, want in cases:
        plan = mutate(p, form, how)
        status, _ = fm.verify(fm.encode(plan))
        if want == "error":
            x, ref = _reference(p, False)
            hit = status == "OK" and fm.rel_err(fm.execute(plan, x), ref) > 1e-3
        else:
            hit = status == want
        caught.append(hit)
        if not hit:
            print(f"      p = {p} form ({form}) '{how}': verify -> {status}, wanted {want}")
    ok = all(caught)
    print(f"{'PASS' if ok else 'FAIL'}  negative controls (planted bugs: P not PERM -> D2; "
          f"CMUL dropped -> I1 in (a), safe but wrong in (b); D over A_0 -> I1; wrong-direction "
          f"kernel -> safe but wrong): {sum(caught)}/{len(caught)} as expected")
    return ok


def _limits():
    """The lowering's limits (rader.md section 1) must raise ValueError, not build a plan or fail
    an assert. p = 11927 is the smallest p whose p - 1 = 2 * 67 * 89 has two prime factors above
    64, in form (a) with either child form."""
    results = []
    for child in ("a", "b"):
        try:
            lower_rader(11927, "a", child=child)
            results.append(f"child ({child}): built a plan")
        except ValueError:
            results.append(None)
        except Exception as e:  # noqa: BLE001  (any other exception is the failure being tested)
            results.append(f"child ({child}): {type(e).__name__}: {e}")
    ok = all(r is None for r in results)
    print(f"{'PASS' if ok else 'FAIL'}  lowering limits: p = 11927 (p - 1 = 2 67 89, two prime "
          f"factors above 64) raises ValueError in form (a), children (a) and (b)")
    for r in results:
        if r:
            print(f"      {r}")
    return ok


def _table_bytes(plan):
    return sum(16 * t.len if t.kind == fm.TAB_COMPLEX else 4 * t.len + (4 * t.len) % 8
               for t in plan.tables)


def _selftest():
    small = _primes(3, 257)
    groups = []
    for form in ("a", "b"):
        for inverse in (False, True):
            label = f"form ({form}) {'inverse' if inverse else 'forward'}"
            groups.append((label, [(p, form, {"inverse": inverse}) for p in small]))
    groups.append(("p in {521, 1031}, forms (a) and (b), both directions",
                   [(p, form, {"inverse": inv}) for p in (521, 1031) for form in ("a", "b")
                    for inv in (False, True)]))
    groups.append(("fused kernel (TW_IN), every case it applies to, forward",
                   [(p, form, {"fuse": True}) for p in small + [521, 1031] for form in ("a", "b")
                    if fusable(p - 1 if form == "a" else padded_length(p))]))
    groups.append(("form (b) with M a power of two, inverse",
                   [(p, "b", {"inverse": True, "m": padded_length(p, power_of_two=True)})
                    for p in small]))
    groups.append(("IN_PLACE, forms (a) and (b), both directions",
                   [(p, form, {"in_place": True, "inverse": inv})
                    for p in (3, 5, 17, 37, 67, 97, 167, 257) for form in ("a", "b")
                    for inv in (False, True)]))
    groups.append(("p = 859 (p - 1 = 2 3 11 13: a generic pass with a twiddle CMUL), form (a)",
                   [(859, "a", {"inverse": inv, "fuse": fu}) for inv in (False, True)
                    for fu in (False, True)]))
    groups.append(("p = 2663 (p - 1 = 2 11^3: T2's third pass CMULs in place on C's buffer), "
                   "form (a), both directions",
                   [(2663, "a", {"inverse": inv}) for inv in (False, True)]))
    # Chains of nested blocks: 4079 -> 2039 -> 1019 -> 509 -> 127 (each p - 1 = 2q or 4q), and
    # 2879 -> 1439 -> 719 -> 359 -> 179 -> 89, the deepest below 4096 (six levels).
    chains = (509, 1019, 2039, 4079, 2879)
    groups.append(("nesting chains, form (a), unpadded children (inverse only up to 2039)",
                   [(p, "a", {"inverse": inv}) for p in chains for inv in (False, True)
                    if p <= 2039 or not inv]))
    groups.append(("nesting chains, form (a), padded children (child form (b)), forward",
                   [(p, "a", {"child": "b"}) for p in chains + (167, 1031)]))
    ok = all([_run_group(name, cases) for name, cases in groups])
    ok = _negative_controls() and ok
    ok = _limits() and ok

    # A few plans, for rader.md section 8 (built and costed again here, not run).
    print("      sizes: ops / W(P) / work_elems / buffers / tables / table bytes")
    for p, form, kw in ((5, "a", {}), (13, "a", {}), (13, "b", {}), (17, "b", {}),
                        (97, "a", {}), (97, "b", {}), (97, "a", {"fuse": True}),
                        (167, "a", {}), (167, "a", {"child": "b"}), (257, "a", {}),
                        (257, "b", {}), (521, "a", {}), (521, "b", {}), (859, "a", {}),
                        (1031, "a", {}), (1031, "a", {"child": "b"}), (1031, "b", {}),
                        (2039, "a", {}), (2039, "b", {}), (2879, "a", {}), (4079, "a", {})):
        plan = lower_rader(p, form, **kw).build()
        n2 = p - 1 if form == "a" else padded_length(p)
        extra = " fused" if kw.get("fuse") else " child (b)" if kw.get("child") else ""
        tag = f"p = {p} form ({form}){extra}, N2 = {n2}"
        print(f"      {tag:<38} {len(plan.ops):>3} / {plan_work(plan):>6} / "
              f"{plan.work_elems:>5} / {len(plan.buffers):>2} / {len(plan.tables):>2} / "
              f"{_table_bytes(plan):>6}")
    print(f"{'PASS' if ok else 'FAIL'}  lower_rader")
    return 0 if ok else 1


def _show(p, form, inverse):
    builder = lower_rader(p, form, inverse=inverse)
    plan = builder.build()
    print(f"p = {p}, form ({form}), {'inverse' if inverse else 'forward'}, g = "
          f"{primitive_root(p)}, work_elems {plan.work_elems}, W(P) {plan_work(plan)}")
    for i, b in enumerate(plan.buffers[2:], start=2):
        print(f"  buffer {i}: SCRATCH [{b.work_off}, {b.work_off + b.len})")
    for i, t in enumerate(plan.tables):
        kind = "COMPLEX" if t.kind == fm.TAB_COMPLEX else (
            "PERM" if t.flags & fm.TAB_PERM else f"INDEX_U32 bound {t.bound}")
        head = t.data[:8] if t.kind != fm.TAB_COMPLEX else []
        print(f"  table {i}: {kind}, len {t.len}{'  ' + str(head) if head else ''}")
    for i, op in enumerate(plan.ops):
        nd = op.ndims

        def slot(s):
            if s.kind == fm.SLOT_NONE:
                return "-"
            kind = "AFF" if s.kind == fm.SLOT_AFFINE else f"IDX(t{s.index})"
            return f"{kind} {s.target} off {s.off} inner {s.inner} strides {list(s.strides[:nd])}"
        print(f"  op {i:>2} {fm.OPCODE_NAMES[op.opcode]:<4} r {op.radix:<2} flags {op.op_flags} "
              f"counts {list(op.counts[:nd])}\n        DST {slot(op.dst)}\n        SRC "
              f"{slot(op.src)}\n        AUX {slot(op.aux)}")
    status = fm.verify(builder.blob())
    print(f"  verify: {status}")


if __name__ == "__main__":
    if len(sys.argv) >= 4 and sys.argv[1] == "--show":
        _show(int(sys.argv[2]), sys.argv[3], len(sys.argv) > 4 and sys.argv[4] == "inv")
        sys.exit(0)
    sys.exit(_selftest())
