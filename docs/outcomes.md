# The secondary outcomes: the analysis of E1 to E3 and T1 to T3

Status: **a piece of PR E of M4**, built early because it depends on nothing else. It computes the
outcomes of `docs/prereg.md` §6 from two tables. `fcp_read` makes those tables from the slot
ledgers ([reader.md](reader.md)).

- Code: `analysis/outcomes.*` and `fcp_outcomes`. `analysis/table.*` holds what it shares with the
  gate ([gate.md](gate.md)): the table reader, the classes and §5's class-stratified bootstrap.
- Tests: `tests/outcomes_test.cpp`.

Everything under `analysis/` is frozen at `model-v1` (`docs/prereg.md` §2). Planning time and
break-even calls (from E0) are not here: [reader.md](reader.md) §4 has the planning times, and
break-even calls are still to come.

## 1. Input

Both tables are tab-separated, with `#` comment lines allowed before the header.

**The plans table:** n, class, role, key, order and predicted, one row per (n, role).
- **role:** a planner (`b0`, `b1`, `b1prime`, `b1fit_1..3`, `b2_1..3`, `b2minus`, `b3m`, `b4`) or an
  audit plan (`audit_00` to `audit_63`).
- **key:** names the plan's bytes: equal keys mean equal bytes, as §3 keys candidates. It is `-` when
  the planner has no plan at n or its plan failed §4. Such a plan is never timed. A planner with no
  row is treated as `-`.
- **order:** the plan's place, from 0, when n's plans are sorted by their bytes lexicographically.
  The held-out best breaks ties with it, so the table need not carry the bytes.
- **predicted:** B2_1's prediction for the plan, in ns. It is given for B2_1's own plan and the audit
  plans, for τ_b and the prediction error, and is NA otherwise.

**The times table:** n, session, key, then t01 to t31.
- The session is E1 to E3 for test-A or T1 to T3 for test-B, never both in one table.
- The key is a plan's key, `twin` or `vdsp`.
- t_r is round r's accepted time per transform, in ns.
- A missing cell is NA in all 31 columns. A cell that is not listed is missing too.

T is the median of the 31 rounds, as §3 defines it.

## 2. G

All logs are natural.

**𝒩_G.** For fit f, a length is in 𝒩_G when B1′-fit_f, B2_f, B2_1 and the twin are present in all
three sessions. A planner with no plan is never present. For fit 1 this is exactly §6's set. For
fits 2 and 3 the code also asks for B2_1, because the guard's null a = ln T(twin) − ln T(B2_1)
needs it.

**The held-out best.** best_N^(−s) is chosen from the plans of the twelve planners and the audit
sample that are present in all three sessions, each key once:
- it is the one with the lowest mean ln T over the other two sessions;
- ties go to the smaller order, that is, the smaller plan bytes;
- vDSP and the twin are never candidates.

**The statistic.** As §6 writes it, with every mean a sum in class order, ascending n:

G = Σ_N mean_s [ln T_s(B1′-fit_f) − ln T_s(B2_f)] / Σ_N mean_s [ln T_s(B1′-fit_f) − ln T_s(best_N^(−s))]

A denominator ≤ 0 gives +∞ when the numerator is > 0, and −∞ otherwise.

**The bootstrap.** One run of §5's bootstrap per G:
- SplitMix64 from 'FCPBSTR1' for test-A and 'FCPBSTR2' for test-B;
- 10 000 replicates;
- each class's members drawn with `below(n_c)`, sorted by n.

On each resample it computes the pooled G, the guard and G of each session alone. The two-sided
interval is the 250th and 9 751st sorted values.

**The guard.** It is den / |𝒩_G| − the mean over 𝒩_G of |ā_N|, with ā_N the mean of a over the three
sessions. G is reported only if the guard's one-sided lower bound (the 500th value) is > 0 and the
point denominator is > 0. Otherwise the report says "no gap to close".

**What is reported:**
- G for fit 1;
- G for fits 2 and 3, each on its own 𝒩_G, with its guard as well;
- G of each session alone, with no guard.

**Test-B.** `fcp_outcomes` with test-B's tables and test-A's computes:
- G(test-B) − G(test-A), pairing replicate i of each, a difference of two infinities of one sign
  being 0;
- the verdict "confirmed" when both G are reported and the two-sided interval contains 0;
- "no verdict" when test-A's G is not reported.

The gate on T1 to T3 is `fcp_gate` on their times table, with §5's bootstrap unchanged.

## 3. Descriptive outcomes

Every p95 is the ⌈0.95·n⌉-th smallest value and the IQR runs from the ⌈0.25·n⌉-th to the
⌈0.75·n⌉-th, as §6 says. The prereg gives no rule for a median, so the code uses the ⌈0.5·n⌉-th, the
same rule. Each outcome uses the N of fit 1's 𝒩_G at which the plans concerned are present in all
three sessions.

**Regret** of each planner and of vDSP:
- R_N = exp(mean_s [ln T_s(P) − ln T_s(best_N^(−s))]) − 1;
- summaries: exp(mean ln(1 + R_N)) − 1, the p95, and the largest R_N with its N (the smallest such
  N on a tie).

**Kendall τ_b**, ties left as ties:
- between B2_1's prediction and ln T_s, over the audit plans that have a prediction and are present
  in all three sessions;
- per session, then averaged over the three;
- the reference: the mean of τ_b(ln T_s, ln T_s′) over the three pairs of sessions;
- both as a median and IQR over N.

An N with fewer than two such plans, or where a τ_b is undefined (one side constant), is skipped and
counted.

**The prediction error** |ln T̂ − ln T_s|. It is pooled over (N, s, plan), for B2_1's plan and the
audit plans, each key once, and summarised by its median and p95.

## 4. Per-length claims

There is one complete table per pair: B1′-fit_1, B2⁻, B3m and vDSP, each against B2_1.

**The family** is every N where both are present in all three sessions, as §6 says; it is not
limited to 𝒩_G.

**For each session:**
- d_{N,s,r} = ln t_r(X) − ln t_r(B2_1) over the 31 rounds;
- p is the two-sided exact sign test of the non-zero d: min(1, 2·P(Bin(m, ½) ≤ min(pos, neg))), and
  1 when m = 0;
- Holm runs across the family, through adjusted p-values: p_(i)·(m − i + 1), made non-decreasing and
  capped at 1. Tied p-values get one adjusted value.

**The claim.** X (or B2_1) is declared slower at N only if:
- the adjusted p is ≤ 0.05 in E1, E2 and E3;
- the median of d has the same sign in all three.

**Calibration** runs on the twin. A pair (N, s) is every session where the twin and B2_1 are both
present, at any N, and it fires if p < 0.05, unadjusted. For each size band of §1:
- p0 is the mean over its pairs of the null probability that p < 0.05 given that pair's number of
  non-zero rounds (0.0294 for 31, as §6 says; the test checks it);
- claims about N in the band are made only if P(Bin(pairs, p0) ≥ fired) > 0.05.

The report lists every declared claim, marked "withheld" where its band's calibration does not
allow it.

## 5. Breakdowns

**The groups:**
- each class;
- `prime_smooth`, `prime_rough` and `large_pf`, each split by largest prime factor ≤ 64 or > 64;
- N > 64.

For each group, the report gives G for fit 1 (with its interval and guard) and the regret summaries.
The gate statistics with N ≤ 64 removed are `fcp_gate --above-64`. That verdict decides nothing.

## 6. `fcp_outcomes`

```
fcp_outcomes --plans FILE --times FILE [--test-a-plans FILE --test-a-times FILE] [--replicates K]
```

It prints the report for the set its times table holds. With test-A's tables beside test-B's, it
adds the confirmation of G.

## 7. Tests

`tests/outcomes_test.cpp` (10 tests, under 0.1 s). The lengths are made up: 10⁷ + k, or lengths
`lengths.tsv` does not list where a size band is needed. The tests cover:
- the sign test against the binomial coefficients written out, including the 0.0294 of §6; Holm on
  a hand example and with ties; the binomial tail against a direct sum;
- τ_b on hand examples with ties; the rank rule (the 151st of 158 for the p95); the size bands; the
  largest prime factor;
- the held-out best: other sessions only, ties by order, a missing candidate never best;
- G on a planted gap (0.1 of a 0.2 gap gives G = 0.5 in every fit and session);
- "no gap to close" when B1′-fit is the best plan, and when the twin's noise swamps a small gap;
- G's bootstrap written out again for 40 replicates: the same replicates, bit for bit;
- test-B's confirmation, with infinities of one sign and of both;
- regret, τ_b and the prediction error on planted values;
- the claims and the calibration: a band whose twin fires in every pair withholds its claims, and a
  pair that shares B2_1's plan makes none;
- the tables read back from text, and refusals.

## 8. Readings for the author to confirm

The prereg leaves these open. The code takes the reading given, and each is a line to change before
`model-v1`:
1. **𝒩_G for fits 2 and 3** also needs B2_1 present, for the twin's null (§2 above).
2. **The guard for fits 2 and 3.** §6 names a guard for G and none for the per-session G. The code
   computes it for fits 2 and 3 too.
3. **One bootstrap per 𝒩_G.** The per-session G and the guard use the pooled G's resamples. Each
   breakdown group runs the bootstrap again from the seed.
4. **Test-B's G and guard** use 'FCPBSTR2', which §6 names for the difference; the test-B gate keeps
   §5's 'FCPBSTR1'.
5. **The median** is the ⌈0.5·n⌉-th smallest value.
6. **Each key once** in τ_b and the prediction error.
7. **Calibration pairs** come from every N, not only 𝒩_G.
