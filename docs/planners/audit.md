# The audit sample

Status: **part of M4's PR D**, built early because it needs only the plan space. It draws the audit
sample of `docs/prereg.md` §6: 64 plans per test length, from the plans B2 searches
([plan-space.md](plan-space.md)). E1 to E3 time them. They are used by:
- Kendall τ_b;
- the prediction error;
- the held-out best, where they are candidates.

- Code: `planner/audit.*`, and the tool `fcp_audit`.
- Tests: `tests/audit_test.cpp`.

Nothing here depends on the model or times anything, so it may run on any length (`docs/prereg.md`
§2). It is frozen at `model-v1` with the rest of the planner.

## 1. The rule

As §6 gives it:
1. For each length, SplitMix64 restarts at `0x4643504155444931` ('FCPAUDI1'). So a length's sample
   does not depend on the other lengths.
2. **The strata** are the root's candidate kind, 1 to 7 of `docs/plan.md` §3:
   - DIT and DIF are both kind 3;
   - an adapter root takes its child's kind.

   In rank order each stratum is a run of consecutive ranks, so `plan_space::first_rank` and
   `count(n, in_place, k)` give it.
3. **The deal.** The 64 places are dealt one at a time, round-robin over the strata in order 1 to 7.
   A stratum with no plans left is skipped. Each place draws its plan when it is dealt.
4. **The draw.** Within a stratum, plans are drawn without replacement as ranks, each below a count c
   by `uniform_below` (plan-space.md §4).
5. **Small lengths.** A length with at most 64 plans takes them all, in rank order, and draws
   nothing.

**One reading the prereg leaves open.** It does not say how "without replacement" combines with
"a rank below a count c". The code reads it this way:
- c is the number of the stratum's plans not yet taken;
- the rank drawn, j < c, picks the j-th of those plans in rank order, counting from 0.

So every place costs exactly one draw, and a small stratum can be emptied. The other reading draws
below the stratum's whole count and draws again on a repeat. Both draw uniformly without
replacement, but not the same plans: a random word taken modulo c and modulo c − 1 gives different
ranks, so the two samples differ at every one of the 160 train lengths. The reading was settled on
19 Dec 2026, by the review that [../outcomes.md](../outcomes.md) §9 describes.

**Plans without a plan.** The sample is drawn from the trees of the grammar, without asking
`lowerable`. A drawn tree without a plan in format v1 leaves the sample and is reported, as
deviation 6 says. `fcp_audit` marks each one. The loader and the error check of §4 come later, with
`accuracy-model-v1.tsv` (PR F).

On the 160 train lengths, out of place, 986 of the 10 240 drawn trees (9.6%) have no plan:

| Stratum | Kind | Drawn | No plan |
|---|---|---|---|
| 1 | codelet | 1 | 0 |
| 2 | direct | 17 | 0 |
| 3 | Cooley-Tukey | 3 236 | 270 |
| 4 | Good-Thomas | 2 501 | 269 |
| 5 | Rader (a) | 1 314 | 447 |
| 6 | Rader (b) | 1 260 | 0 |
| 7 | Bluestein | 1 911 | 0 |

So a test length's sample will hold somewhat fewer than 64 plans, and fewer still where Rader (a)
is a large stratum.

**The placement.** `fcp_aa` times its plans out of place and forward, so `fcp_audit` draws out of
place unless given `--in-place`. The launcher (PR E) fixes the
placement of E1 to E3, and the sample must be drawn in the same one.

## 2. `fcp_audit`

```
fcp_audit --set train|testA|testB|stress [--in-place]
fcp_audit N... [--in-place]
```

It writes one row per drawn tree, tab-separated, with the columns n, place, stratum, rank,
lowerable and tree:
- lengths ascending, places in the order dealt;
- the rank in decimal;
- the tree in its canonical text, with no K recorded.

A length named on its own must not be a test length (deviation 1); `--set testA` and `--set testB`
are how the test lengths are drawn. Drawing every train length takes under a second.

## 3. Tests

`tests/audit_test.cpp` (6 tests, 2 s in a release build):
- the strata are the kinds 1 to 7, and an adapter takes its child's kind;
- lengths 1 to 4, in both placements, take every plan in rank order and draw nothing;
- at every train length in both placements:
  - 64 plans, none twice;
  - each place's stratum is the one the round-robin deals, worked out from the strata's sizes;
  - each rank is in its stratum's run, and `rank(at(r)) == r`;
- **the rule written out again** with an explicit list of every stratum's plans, at every non-test
  n up to 64 that has between 65 and 30 000 plans in a placement:
  - the same ranks, place by place;
  - a stratum with no more plans than places is taken whole;
- the sample depends on the seed alone;
- **the test lengths:** one aggregate case, which names no length, checks that every one has a
  sample that passes the same checks.
