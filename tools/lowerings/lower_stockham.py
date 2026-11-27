#!/usr/bin/env python3
"""Stockham autosort Cooley-Tukey, lowered to plan format v1 (docs/format.md).

docs/lowerings/stockham-ct.md is this lowering on paper: the math, every slot as a formula, and
the rule-by-rule argument for every op. This file is its executable form, checked against the
format model in tools/fmt_model.py.

    greedy_desc(n), greedy_asc(n), primes_asc(n), orderings(n)    radix orderings
    geometry(n, radices)              the (l, r, m) of every pass, l * r * m == n
    schedule(k, in_place, odd)        the buffer each pass reads and writes
    stockham(n, radices, ...)         a fmt_model.Builder holding the plan
    plan_stats(plan)                  passes, ops, work_elems, tables, W(P), blob bytes
    expected_stats(n, radices, ...)   the same, from the closed forms in the doc (section 7)

    python3 -I tools/lowerings/lower_stockham.py           the test; exit status 1 on failure
    python3 -I tools/lowerings/lower_stockham.py --stats   the resource table for a few n

One pass, for n = l * r * m (l is the product of the radices before it, m of those after),
turns the l-point DFTs of the n/l decimated subsequences into the (l*r)-point DFTs of the m
decimated subsequences. With b < l, a < m and j, k < r, in the DIT form (TW_IN):

    dst[b + l*k + l*r*a] = sum_j ( src[b + l*a + l*m*j] * w_{l*r}^(j*b) ) * w_r^(j*k)

So each pass is ONE DFT op of radix r over the loops (b, a) with counts (l, m): SRC has inner
l*m and strides (1, l), DST has inner l and strides (1, l*r). The DIF form (TW_OUT) has the same
SRC and DST and multiplies output k by w_{r*m}^(a*k) after the butterfly instead.
"""

import math
import os
import random
import sys
from dataclasses import replace

# tools/ is one directory up. Under -I the script's own directory is not on sys.path either, so
# the import needs this line in any case.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
import fmt_model as fm  # noqa: E402  (needs the sys.path line above)

IN, OUT = fm.IN_ID, fm.OUT_ID
LARGEST_FIRST = tuple(sorted(fm.FIXED_RADICES, reverse=True))  # 16, 8, 7, 5, 4, 3, 2
PRIMES = (2, 3, 5, 7)
TOLERANCE = 1e-12  # the task's bound on ||y - dft_naive(x)|| / ||dft_naive(x)||
LARGE_N = (1024, 2048, 3000, 4096)


# ---------------------------------------------------------------------------------------------
# Radix orderings. A planner picks the order by cost; these three are the test's fixed choices.

def is_smooth(n):
    """n >= 1 has no prime factor above 7."""
    for p in PRIMES:
        while n % p == 0:
            n //= p
    return n == 1


def greedy_desc(n):
    """Largest radix first: repeatedly split off the largest fixed radix that divides what is
    left. 3000 -> [8, 5, 5, 5, 3]; 512 -> [16, 16, 2]."""
    radices = []
    while n > 1:
        for r in LARGEST_FIRST:
            if n % r == 0:
                break
        else:
            raise ValueError(f"{n} has a prime factor above 7")
        radices.append(r)
        n //= r
    return radices


def greedy_asc(n):
    """The radices of greedy_desc, smallest first, so the big radices run where l is large."""
    return sorted(greedy_desc(n))


def primes_asc(n):
    """One pass per prime factor, smallest first: 12 -> [2, 2, 3]."""
    radices = []
    for p in PRIMES:
        while n % p == 0:
            radices.append(p)
            n //= p
    if n != 1:
        raise ValueError("n has a prime factor above 7")
    return radices


def orderings(n):
    """The distinct radix orderings the test runs for n, by name. Only n = 2 and the powers of
    3, 5 and 7 have a single one: 9 and 25 are not fixed radices, so 3^a is [3] * a, etc."""
    found = {}
    for name, ordering in (("greedy-desc", greedy_desc), ("greedy-asc", greedy_asc),
                           ("primes-asc", primes_asc)):
        radices = ordering(n)
        if radices not in found.values():
            found[name] = radices
    return found


# ---------------------------------------------------------------------------------------------
# The lowering

def geometry(n, radices):
    """The (l, r, m) of every pass: l is the product of the radices before it and m of those
    after it, so l * r * m == n. The first pass has l == 1 and the last has m == 1."""
    if math.prod(radices) != n:
        raise ValueError(f"radices {radices} do not multiply to {n}")
    passes, l = [], 1
    for r in radices:
        passes.append((l, r, n // (l * r)))
        l *= r
    return passes


def twiddle_free(l, m, tw):
    """DIT twiddles w_{l*r}^(j*b) are all 1 when l == 1 (the first pass); DIF twiddles
    w_{r*m}^(a*k) are all 1 when m == 1 (the last pass). That pass gets no AUX at all."""
    return l == 1 if tw == "in" else m == 1


def twiddle_segment(l, r, m, tw, inverse):
    """The twiddles of one pass, in the order its AUX slot addresses them."""
    if tw == "in":  # T[j*l + b] = w_{l*r}^(j*b), multiplies input j of the butterfly at b
        return [fm.omega(l * r, j * b, inverse) for j in range(r) for b in range(l)]
    # T[k*m + a] = w_{r*m}^(a*k), multiplies output k of the butterfly at a
    return [fm.omega(r * m, a * k, inverse) for k in range(r) for a in range(m)]


def pass_slots(l, r, m, src, dst):
    """SRC and DST of one pass over the loops (b, a), counts (l, m). Element j of invocation
    (b, a) is src[b + l*a + (l*m)*j]; output k goes to dst[b + (l*r)*a + l*k]."""
    src_slot = fm.aff(src, off=0, inner=l * m, strides=[1, l])
    dst_slot = fm.aff(dst, off=0, inner=l, strides=[1, l * r])
    return src_slot, dst_slot


def twiddle_slot(table, base, l, m, tw):
    """AUX of a twiddled pass: segment `base` of the one COMPLEX table (see twiddle_segment)."""
    if tw == "in":  # depends on (b, j): stride 1 along b, 0 along a
        return fm.aff(table, off=base, inner=l, strides=[1, 0])
    return fm.aff(table, off=base, inner=m, strides=[0, 1])  # depends on (a, k)


def schedule(k, in_place=False, odd="inplace"):
    """The (source, destination) buffer roles of the k passes, and whether a COPY S -> OUT ends
    the plan. Roles are "IN", "OUT" and "S" (one SCRATCH of n elements). A pass whose source and
    destination are both "OUT" runs in place; only the last pass (m == 1) can, because only
    there SRC and DST are the same slot (A1).

    Without IN_PLACE the passes ping-pong between OUT and S, and the first destination is chosen
    by parity: pass p (1-based) writes OUT when k - p is even, so the last pass writes OUT. The
    `odd` argument is not used then.

    With IN_PLACE, IN and OUT are one memory, and the plan names it only as buffer 1 (format
    section 4; D3 rejects a slot on buffer 0), so pass 1 reads "OUT", which IN_PLACE starts full.
    A Stockham pass reads and writes with different addressing, which A1 rejects; so pass 1
    writes S, and pass p writes OUT when p is even. An even k ends in OUT. For an odd k:
      odd="inplace"  the last pass runs in place on OUT (buffer 1 in both slots): no extra op,
                     no extra memory. For k == 1 that is the whole plan.
      odd="copy"     the last pass writes S, then a COPY S -> OUT: one more op, n more
                     element-steps, the same scratch.
    """
    if k < 1 or odd not in ("inplace", "copy"):
        raise ValueError(f"k = {k}, odd = {odd!r}")
    roles, src = [], "OUT" if in_place else "IN"
    for p in range(1, k + 1):
        if not in_place:
            dst = "OUT" if (k - p) % 2 == 0 else "S"
        elif p == k and k % 2 == 1 and odd == "inplace":
            src, dst = "OUT", "OUT"  # for k >= 3, pass k - 1 (even) wrote OUT
        else:
            dst = "OUT" if p % 2 == 0 else "S"
        roles.append((src, dst))
        src = dst
    final_copy = in_place and k % 2 == 1 and odd == "copy"
    return roles, final_copy


def stockham(n, radices, inverse=False, in_place=False, tw="in", odd="inplace",
             generic_pass=False, sched=None):
    """The Stockham plan for n with the given radix order (product n), as a fmt_model.Builder.

    tw="in" is DIT: twiddles fused into the inputs of passes 2..k (TW_IN). tw="out" is DIF:
    fused into the outputs of passes 1..k-1 (TW_OUT). All twiddles live in one COMPLEX table,
    one segment per twiddled pass, which keeps the plan at <= 2 tables for composition with
    other lowerings (64-table limit).

    A radix outside {2, 3, 4, 5, 7, 8, 16} (a generic radix, up to 64) is accepted only on the
    twiddle-free pass, because section 3 does not allow GENERIC with TW_IN or TW_OUT.
    generic_pass=True runs the twiddle-free pass with the GENERIC codelet even when its radix is
    fixed. sched replaces schedule()'s result and exists only to inject planner bugs (controls).
    """
    if tw not in ("in", "out"):
        raise ValueError(f"tw = {tw!r}")
    b = fm.Builder(n, inverse=inverse, in_place=in_place)
    if n == 1:
        # No radix applies: the DFT of length 1 is the identity. One COPY writes OUT (F1); with
        # IN_PLACE it is an in-place COPY of buffer 1, a no-op that the verifier still counts.
        b.copy(dst=fm.aff(OUT), src=fm.aff(OUT if in_place else IN))
        return b
    passes = geometry(n, radices)
    roles, final_copy = sched if sched is not None else schedule(len(passes), in_place, odd)
    ids = {"IN": IN, "OUT": OUT}
    for pair in roles:  # one SCRATCH of n elements per other role, in order of first use
        for role in pair:
            if role not in ids:
                ids[role] = b.scratch(n)

    values, bases = [], []
    for l, r, m in passes:
        if twiddle_free(l, m, tw):
            bases.append(None)
        else:
            bases.append(len(values))
            values.extend(twiddle_segment(l, r, m, tw, inverse))
    table = b.complex_table(values) if values else None

    for (l, r, m), (src, dst), base in zip(passes, roles, bases):
        src_slot, dst_slot = pass_slots(l, r, m, ids[src], ids[dst])
        counts = [l, m]
        generic = r not in fm.FIXED_RADICES or (generic_pass and base is None)
        if not generic and base is None:
            b.dft(r, dst=dst_slot, src=src_slot, counts=counts)
        elif not generic:
            b.dft(r, dst=dst_slot, src=src_slot, counts=counts, tw=tw,
                  twiddles=twiddle_slot(table, base, l, m, tw))
        elif base is None and 2 <= r <= fm.RADIX_MAX:
            b.generic_dft(r, dst=dst_slot, src=src_slot, roots=b.roots(r), counts=counts)
        else:
            raise ValueError(f"radix {r} on pass (l={l}, m={m}) needs twiddles, and format v1 "
                             f"has no GENERIC DFT with TW_IN or TW_OUT")
    if final_copy:
        b.copy(dst=fm.aff(OUT, strides=[1]), src=fm.aff(ids["S"], strides=[1]), counts=[n])
    return b


# ---------------------------------------------------------------------------------------------
# Costs

def plan_stats(plan):
    """What a built plan costs, counted from its ops and tables."""
    work = 0
    for op in plan.ops:
        e_dst, e_src, _, _ = fm.schema(op.opcode, op.radix, op.op_flags)
        work += math.prod(op.counts) * max(e_dst, e_src)  # section 5's W(P)
    return {"passes": sum(op.opcode == fm.OP_DFT for op in plan.ops), "ops": len(plan.ops),
            "work_elems": plan.work_elems, "tables": len(plan.tables),
            "entries": sum(t.len for t in plan.tables), "W": work,
            "bytes": len(fm.encode(plan))}


def expected_stats(n, radices, in_place=False, tw="in", odd="inplace", generic_pass=False):
    """The same numbers from the closed forms in docs/lowerings/stockham-ct.md section 7, so
    the test checks the doc's formulas against every plan it builds."""
    if n == 1:
        ops, k, copy, scratch, twiddle_entries, generic_entries = 1, 0, 0, False, 0, 0
    else:
        k = len(radices)
        copy = int(in_place and k % 2 == 1 and odd == "copy")
        ops, scratch = k + copy, k >= 2 or copy == 1
        prefix = [math.prod(radices[:p]) for p in range(k + 1)]  # L_0 = 1, ..., L_k = n
        if tw == "in":  # pass p has a segment of l*r = L_p entries, for p >= 2
            twiddle_entries = sum(prefix[p] for p in range(2, k + 1))
            free_radix = radices[0]
        else:  # pass p has r*m = n / L_(p-1) entries, for p <= k - 1
            twiddle_entries = sum(n // prefix[p - 1] for p in range(1, k))
            free_radix = radices[-1]
        generic = free_radix not in fm.FIXED_RADICES or generic_pass
        generic_entries = free_radix if generic else 0
    tables = int(twiddle_entries > 0) + int(generic_entries > 0)
    entries = twiddle_entries + generic_entries
    buffers = 2 + int(scratch)
    size = (fm.HEADER_SIZE + fm.BUFFER_ENTRY_SIZE * buffers + fm.TABLE_ENTRY_SIZE * tables
            + fm.OP_RECORD_SIZE * ops + 16 * entries)  # COMPLEX data needs no padding
    # A pass of radix r has n / r invocations, so a codelet pass costs n element-steps and the
    # GENERIC pass of radix g = generic_entries costs n g (g^2 per invocation, format section 5).
    if n == 1:
        work = 1  # the COPY
    else:
        work = n * (k + copy) + (n * (generic_entries - 1) if generic_entries else 0)
    return {"passes": k, "ops": ops, "work_elems": n if scratch else 0, "tables": tables,
            "entries": entries, "W": work, "bytes": size}


# ---------------------------------------------------------------------------------------------
# Test

_inputs, _refs = {}, {}


def reference(n, inverse):
    """A fixed pseudo-random input of length n and its dft_naive, cached per (n, direction)."""
    if n not in _inputs:
        rng = random.Random(n)
        _inputs[n] = [complex(rng.uniform(-1, 1), rng.uniform(-1, 1)) for _ in range(n)]
    if (n, inverse) not in _refs:
        _refs[(n, inverse)] = fm.dft_naive(_inputs[n], inverse)
    return _inputs[n], _refs[(n, inverse)]


def run_case(n, radices, inverse=False, in_place=False, tw="in", odd="inplace",
             generic_pass=False):
    """Build one plan, verify it, round-trip it, check its costs and run the plan the verifier
    parsed. Returns (problem or None, rel err or None)."""
    try:
        builder = stockham(n, radices, inverse, in_place, tw, odd, generic_pass)
    except ValueError as e:
        return f"lowering refused: {e}", None
    blob = builder.blob()
    status, detail = fm.verify(blob)
    if status != "OK":
        return f"verify -> {status} ({detail})", None
    plan = fm.decode(blob)
    if fm.encode(plan) != blob:
        return "encode(decode(blob)) != blob", None
    got = plan_stats(plan)
    want = expected_stats(n, radices, in_place, tw, odd, generic_pass)
    if got != want:
        return f"costs {got} != doc formulas {want}", None
    x, ref = reference(n, inverse)
    err = fm.rel_err(fm.execute(plan, x), ref)
    if not err < TOLERANCE:
        return f"rel err {err:.2e}", err
    return None, err


class Tally:
    """Plans run, the largest error, and the problems of one test group."""

    def __init__(self):
        self.plans, self.max_err, self.problems = 0, 0.0, []

    def run(self, n, radices, **variant):
        problem, err = run_case(n, radices, **variant)
        self.plans += 1
        if err is not None:
            self.max_err = max(self.max_err, err)
        if problem:
            options = " ".join(f"{k}={v}" for k, v in variant.items())
            self.problems.append(f"n={n} {radices} {options}: {problem}")


def variants():
    """Direction x placement x twiddle side: the 8 plans run per radix ordering."""
    for inverse in (False, True):
        for in_place in (False, True):
            for tw in ("in", "out"):
                yield {"inverse": inverse, "in_place": in_place, "tw": tw}


SMALL_N = [n for n in range(2, 513) if is_smooth(n)]


def group_small():
    t, two_or_more = Tally(), 0
    for n in SMALL_N:
        found = orderings(n)
        two_or_more += len(found) >= 2
        for radices in found.values():
            for v in variants():
                t.run(n, radices, **v)
    single = [n for n in SMALL_N if len(orderings(n)) == 1]
    return t, (f"every 7-smooth n in [2, 512] ({len(SMALL_N)} n, {two_or_more} with 2 or 3 "
               f"orderings, {len(single)} with one: {single}); fwd+inv x OOP+IN_PLACE x "
               f"TW_IN+TW_OUT: {t.plans} plans")


def generic_orderings(n):
    """For n = p^a (the n with one fixed-radix ordering): merge the largest power of p that is
    at most 64 into one GENERIC radix g, run on the twiddle-free pass: first for DIT, last for
    DIF. 81 -> DIT [27, 3], DIF [3, 27]."""
    factors = primes_asc(n)  # [p] * a
    p, g, merged = factors[0], factors[0], 1
    while merged < len(factors) and g * p <= fm.RADIX_MAX:
        g *= p
        merged += 1
    rest = factors[merged:]  # the factors not merged into g
    return {"in": [g] + rest, "out": rest + [g]}


def group_single():
    t = Tally()
    single = [n for n in SMALL_N if len(orderings(n)) == 1]
    for n in single:
        by_side = generic_orderings(n)
        for v in variants():
            t.run(n, by_side[v["tw"]], generic_pass=True, **v)
    return t, (f"second lowering for the {len(single)} single-ordering n: one GENERIC radix "
               f"<= 64 on the twiddle-free pass (prime n <= 7: same order, GENERIC codelet); "
               f"8 variants each: {t.plans} plans")


def group_copy():
    t = Tally()
    for n in SMALL_N:
        for radices in orderings(n).values():
            if len(radices) % 2 == 1:
                for inverse in (False, True):
                    for tw in ("in", "out"):
                        t.run(n, radices, inverse=inverse, in_place=True, tw=tw, odd="copy")
    return t, (f"IN_PLACE with odd k, final COPY S -> OUT instead of an in-place last pass, "
               f"every n in [2, 512] and ordering with odd k, fwd+inv x TW_IN+TW_OUT: "
               f"{t.plans} plans")


def group_large():
    t = Tally()
    for n in LARGE_N:
        for v in variants():
            t.run(n, greedy_desc(n), **v)
    orders = ", ".join(f"{n} {greedy_desc(n)}" for n in LARGE_N)
    _inputs.clear()  # the large references are not needed again
    _refs.clear()
    return t, f"greedy-desc ({orders}), 8 variants each: {t.plans} plans"


def group_n1():
    t = Tally()
    for inverse in (False, True):
        for in_place in (False, True):
            t.run(1, [], inverse=inverse, in_place=in_place)
    return t, f"n = 1 (one COPY; outside the task's range): {t.plans} plans"


def group_controls():
    """Planner bugs injected on purpose. The verifier must reject each with the named rule, or,
    for the last two, accept the plan while the error check fails: so the test can fail."""
    t = Tally()
    no_copy = False
    cases = []

    b = stockham(12, [4, 3], in_place=True, sched=([("OUT", "OUT"), ("OUT", "S")], no_copy))
    cases.append(("IN_PLACE: pass 1 writes OUT, the memory it reads", b.build(), "A1"))

    b = stockham(12, [4, 3], in_place=True, sched=([("IN", "S"), ("S", "OUT")], no_copy))
    cases.append(("IN_PLACE: pass 1 reads the input as buffer 0", b.build(), "D3"))

    b = stockham(8, [2, 2, 2], sched=([("IN", "S"), ("S", "S"), ("S", "OUT")], no_copy))
    cases.append(("pass 2 of 3 (m = 2) run in place: SRC and DST slots differ", b.build(), "A1"))

    plan = stockham(8, [2, 2, 2]).build()  # pass 2: l = 2, r = 2, DST strides (1, 4)
    plan.ops[1].dst = replace(plan.ops[1].dst, strides=(1, 2, 0, 0))
    cases.append(("pass 2 DST a-stride l instead of l*r", plan, "D1"))

    plan = stockham(12, [4, 3]).build()
    del plan.ops[0]
    cases.append(("pass 1 dropped: pass 2 reads a SCRATCH never written", plan, "I1"))

    b = stockham(12, [4, 3], sched=([("IN", "S"), ("S", "S2")], no_copy))
    cases.append(("ping-pong between two SCRATCH buffers, OUT never written", b.build(), "F1"))

    plan = stockham(12, [4, 3]).build()
    plan.ops[1].aux = replace(plan.ops[1].aux, off=plan.ops[1].aux.off + 1)
    cases.append(("twiddle AUX off one past its segment", plan, "O3"))

    b = stockham(12, [4, 3], sched=([("IN", "OUT"), ("OUT", "S")], no_copy))
    cases.append(("wrong parity: the last pass lands in S", b.build(), "wrong"))

    plan = stockham(12, [4, 3]).build()
    plan.tables[0].data = [v.conjugate() for v in plan.tables[0].data]
    cases.append(("twiddles of the other direction", plan, "wrong"))

    for name, plan, expect in cases:
        t.plans += 1
        status, detail = fm.verify(fm.encode(plan))
        if expect != "wrong":
            if status != expect:
                t.problems.append(f"{name}: verify -> {status} ({detail}), want {expect}")
            continue
        if status != "OK":
            t.problems.append(f"{name}: verify -> {status} ({detail}), want OK")
            continue
        x, ref = reference(plan.n, plan.inverse)
        err = fm.rel_err(fm.execute(plan, x), ref)
        if err < 1e-3:  # it must be wrong by far more than TOLERANCE
            t.problems.append(f"{name}: rel err {err:.1e}, want a wrong answer")
    rules = ", ".join(expect for _, _, expect in cases)
    return t, (f"{t.plans} injected planner bugs: rejected by {rules} (the last two verify OK "
               f"and give a wrong answer: rel err >= 1e-3)")


def print_stats():
    """The resource table of docs/lowerings/stockham-ct.md section 7."""
    print("| n | ordering | k | ops (OOP / IN_PLACE) | work_elems | twiddle entries (DIT / DIF) "
          "| W(P) | blob bytes (DIT, OOP) |")
    print("|---|---|---|---|---|---|---|---|")
    for n in (2, 8, 12, 60, 64, 512, 1000, 3000, 4096):
        for name, radices in orderings(n).items():
            if name == "greedy-asc":
                continue
            oop = plan_stats(stockham(n, radices).build())
            inp = plan_stats(stockham(n, radices, in_place=True).build())
            dif = plan_stats(stockham(n, radices, tw="out").build())
            print(f"| {n} | {name} {radices} | {oop['passes']} | {oop['ops']} / {inp['ops']} "
                  f"| {oop['work_elems']} | {oop['entries']} / {dif['entries']} | {oop['W']} "
                  f"| {oop['bytes']} |")


def main(argv):
    if "--stats" in argv:
        print_stats()
        return 0
    all_ok = True
    for name, group in (("small", group_small), ("single", group_single),
                        ("copy", group_copy), ("large", group_large), ("n=1", group_n1),
                        ("controls", group_controls)):
        tally, summary = group()
        ok = not tally.problems
        all_ok = all_ok and ok
        err = f", max rel err {tally.max_err:.1e}" if name != "controls" else ""
        print(f"{'PASS' if ok else 'FAIL'}  {name:<8} {summary}{err}")
        for problem in tally.problems[:10]:
            print(f"        {problem}")
        if len(tally.problems) > 10:
            print(f"        ... and {len(tally.problems) - 10} more")
    print(f"{'PASS' if all_ok else 'FAIL'}  lower_stockham")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
