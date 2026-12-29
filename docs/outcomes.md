# The secondary outcomes: the analysis of E1 to E3 and T1 to T3

Status: **a piece of PR E of M4**, built early because it depends on nothing else. It computes the
outcomes of `docs/prereg.md` §6 from two tables. `fcp_read` makes those tables from the slot
ledgers ([reader.md](reader.md)).

- Code: `analysis/outcomes.*` and `fcp_outcomes`. `analysis/table.*` holds what it shares with the
  gate ([gate.md](gate.md)): the table reader, the classes and §5's class-stratified bootstrap.
- Tests: `tests/outcomes_test.cpp`.

Everything under `analysis/` is frozen at `model-v1` (`docs/prereg.md` §2).

## 1. Input

Both tables are tab-separated, with `#` comment lines allowed before the header.

**The plans table:** n, class, role, key, order and predicted, one row per (n, role).
- **role:** a planner (`b0`, `b1`, `b1prime`, `b1fit_1..3`, `b2_1..3`, `b2minus`, `b3m`, `b4`) or an
  audit plan (`audit_00` to `audit_63`).
- **key:** names the plan's bytes: equal keys mean equal bytes, as §3 keys candidates. It is `-` when
  the planner has no plan at n or its plan failed §4. Such a plan is never timed. A planner with no
  row is treated as `-`. B3m and B4 have `NA`, at every n, when E0 (T0) ended early.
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

**The planning table** is optional: `fcp_read`'s `planning.tsv` for E0, or for T0 beside test-B's
tables ([reader.md](reader.md) §4). Only §4 below uses it. A row is refused when its planner is
unknown or given twice, when its time is not above 0, or when its plan is not the one the plans
table has for that planner.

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
- SplitMix64 from 'FCPBSTR1', for test-A and for test-B;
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
- G of each session alone, with no guard;
- every length that is not in fit 1's 𝒩_G, with the reason and, as §5 asks, ln T_s(B1′-fit_1) −
  ln T_s(B2_1) in each session where both are present.

**When E0 or T0 ended early**, §3 has "every outcome that uses best_N, B3m, B4 or planning time"
reported as not computed. A plans table with `NA` for B3m and B4 says so. The report then has "not
computed: E0 ended early" in place of G (all fits and groups), test-B's confirmation, regret, B3m's
claims, planning time and break-even calls. The gate, τ_b, the prediction error, the calibration and
the other claims use none of these and stay. An E0 in which every attempt was void did not end
early: each length had its three, and best_N is taken over the other plans.

**Test-B.** `fcp_outcomes` with test-B's tables and test-A's computes:
- G(test-B) − G(test-A), pairing replicate i of each, a difference of two infinities of one sign
  being 0. Here alone test-B's replicates come from a second bootstrap, from 'FCPBSTR2';
- the verdict "confirmed" when both G are reported and the two-sided interval contains 0;
- "no verdict" when test-A's G is not reported.

The gate on T1 to T3 is `fcp_gate` on their own gate times table, which `fcp_read` writes beside the
outcomes' tables, with §5's bootstrap unchanged.

**Test-B without some lengths.** `--without n8` leaves out N = 8, whose times were seen before the
prereg (§2), and `--without root18` the 18 lengths whose root candidates E0 times (deviation 10).
Both programs take it, for test-B only. So each is run three times on test-B.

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

## 4. Planning time and break-even calls

Both come from E0's planning times (T0's for test-B), over the N of fit 1's 𝒩_G where the planners
concerned are present in all three sessions. Both are given three times:
- `measured`: with the planning times as measured;
- `less_spins`: less 0.1 s for each spin in them, as deviation 4 asks;
- `less_waits`: less their waits for a quiet Mac, as deviation 16 asks. The spins are still in.

**Planning time** of each planner, of vDSP, and of B4 without the B3m run before it (`b4_own`): the
median, the IQR and the p95 over N, by §3's rank rule.

**Break-even calls.** §6 names them without a formula. For planners X and Y at N, let C be the
planning time and T = exp(mean_s ln T_s). The break-even calls K of X over Y are the least whole
k ≥ 0 such that C_X + j·T_X ≤ C_Y + j·T_Y for every j ≥ k:

| Case | K |
|---|---|
| C_X ≤ C_Y and T_X ≤ T_Y | 0 |
| C_X > C_Y and T_X < T_Y | ⌈(C_X − C_Y) / (T_Y − T_X)⌉ |
| otherwise | never |

- **The table is the definition**, worked out in doubles. Trying one j after another would not be
  the same: near T_X = T_Y the sums round, and the inequality can hold at one j and fail at the
  next. K is kept as a double, since an hour's planning against a near tie gives more calls than a
  64-bit integer holds.
- **"Never" has two kinds of N in it:** X dearer to plan and no faster, and X cheaper to plan but
  slower, which is ahead for its first calls and behind for good after them.
- **The same plan.** Where X and Y chose the same bytes they share one timed candidate (§3), so
  T_X = T_Y exactly, and K is 0 or never by the planning times alone. Each pair has two lines: `all`
  counts those N, and `differ` leaves them out. Neither line would do by itself:
  - B2_1 and B2⁻ run one search, so the noise of two planning times chooses between 0 and never at
    the many N where they agree.
  - B2_1 is far dearer to plan than B1. Where they agree, its planning bought nothing. Leaving those
    N out would hide that.
- **No planning time.** An N with no valid E0 part is counted as `no_time`, and left out.
- **Summaries:** how many N have K = 0, a finite K above 0, and never; and K's median, IQR and p95
  over all of these, never counting as +∞.

| X | Y |
|---|---|
| B2_1 | B0, B1, B1′, B1′-fit_1, B2⁻ and vDSP, one pair each |
| B3m | B2_1 |
| B4 | B2_1 |
| B4 without B3m's time (`b4_own`) | B2_1 |

B4's planning time counts B3m's, whose pieces it uses. That includes pieces only B3m asked about, so
it is too high for B4 alone. `b4_own` leaves B3m's time out and is too low. The two pairs bound it.

## 5. Per-length claims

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

## 6. Breakdowns

**The groups:**
- each class;
- `prime_smooth`, `prime_rough` and `large_pf`, each split by largest prime factor ≤ 64 or > 64;
- N > 64.

For each group, the report gives G for fit 1 (with its interval and guard) and the regret summaries.
The gate statistics with N ≤ 64 removed are `fcp_gate --above-64`. That verdict decides nothing.

## 7. `fcp_outcomes`

```
fcp_outcomes --plans FILE --times FILE [--planning FILE]
             [--test-a-plans FILE --test-a-times FILE] [--without n8|root18]
             [--replicates K]
```

It prints the report for the set its times table holds. With test-A's tables beside test-B's, it
adds the confirmation of G. `tools/plot.py` draws the reports ([figures.md](figures.md)).

## 8. Tests

`tests/outcomes_test.cpp` (15 tests, under 0.2 s). The lengths are made up: 10⁷ + k, or lengths
`lengths.tsv` does not list where a size band is needed. The tests cover:
- the sign test against the binomial coefficients written out, including the 0.0294 of §6; Holm on
  a hand example and with ties; the binomial tail against a direct sum;
- τ_b on hand examples with ties; the rank rule (the 151st of 158 for the p95); the size bands; the
  largest prime factor;
- the held-out best: other sessions only, ties by order, a missing candidate never best;
- G on a planted gap (0.1 of a 0.2 gap gives G = 0.5 in every fit and session);
- "no gap to close" when B1′-fit is the best plan, and when the twin's noise swamps a small gap;
- G's bootstrap written out again for 40 replicates: the same replicates, bit for bit;
- test-B's confirmation, with infinities of one sign and of both, and test-B's own G, interval and
  guard equal to test-A's on the same numbers;
- break-even calls at each edge of the table, and against the definition's words on 300 small whole
  numbers; a K past every integer type; planning times and the pairs on planted lengths, with a
  shared plan, a missing time, spins and waits;
- regret, τ_b and the prediction error on planted values;
- the claims and the calibration: a band whose twin fires in every pair withholds its claims, and a
  pair that shares B2_1's plan makes none;
- an E0 that ended early: what is not computed, and that the rest is as it was;
- the lengths left out of 𝒩_G, with their reasons, and test-B without some lengths;
- the tables read back from text, and refusals.

## 9. Readings

The prereg leaves these open. They were settled on 19 Dec 2026: the author asked for an adversarial
review of them, and for its result to decide. Two reviewers tried to break each one with runs on
made-up tables, and every finding was run again before it counted.
1. **𝒩_G for fits 2 and 3** also needs B2_1 present, for the twin's null (§2 above).
2. **The guard for fits 2 and 3.** §6 names a guard for G and none for the per-session G. The code
   computes it for fits 2 and 3 too.
3. **One bootstrap per 𝒩_G.** The per-session G and the guard use the pooled G's resamples. Each
   breakdown group runs the bootstrap again from the seed. In a small group the interval is narrow
   because there is little to resample, so each line has its number of lengths.
4. **Test-B's own G, interval and guard** use §5's 'FCPBSTR1'; 'FCPBSTR2' serves the difference
   alone. §6 gives the interval "the bootstrap of §5" and puts the guard "on the same resamples",
   and names 'FCPBSTR2' only for the difference. *Changed by the review:* the code had used
   'FCPBSTR2' for all of them, and on made-up numbers near the guard's edge the label E or T alone
   then changed the verdict.
5. **The median** is the ⌈0.5·n⌉-th smallest value.
6. **Each key once** in τ_b and the prediction error.
7. **Calibration pairs** come from every N, not only 𝒩_G. A band with no pair allows claims, since
   §6's probability is then 1; the report's `pairs` column shows it.
8. **Break-even calls** are as §4 above defines them. *Changed by the review:* each pair is given
   with and without the N where both planners have the same plan, the formulas are the definition,
   and B4 is compared with and without B3m's time. With θ0 as B2_1's stand-in, 65 of the 102 train
   lengths up to 20 000 have the same plan for B2_1 and B2⁻.

A second review on the same day, of evaluation mode, added four things that the prereg asks for and
the code lacked: what an E0 that ended early calls off, the lengths left out of 𝒩_G, test-B without
N = 8 and without deviation 10's 18 lengths, and the gate on T1 to T3.

## 10. The second version

`eval/recheck.py` works out the outcomes of prereg §5 and §6 again, in standard-library Python,
from the same tables. It was written from the prereg, its deviations and these pages, and committed
before its author had read the frozen code. `--check REPORT` compares it with a report of `fcp_gate`
or `fcp_outcomes`, line by line: counts, names and verdicts exactly, numbers to the six digits that
a report prints. Both draw the same resamples, so nothing is left to Monte Carlo error.
`tests/eval_recheck_test.py` holds the two together on the fixtures, the null control and made-up
sets, and refuses a report with any one number changed. `eval/open_set.py` runs `--check` on every
report when a set is opened, and keeps the answers beside them in `recheck.txt`. The frozen
programs' reports stay the registered ones: a difference stops nothing, but the command warns of it
and ends with exit status 3. The second version does not check:
- **the tables.** `fcp_read` makes them, and both versions read the same ones;
- **the readings** of §9 and of [gate.md](gate.md) §6. The second version follows them, so a wrong
  one would be wrong in both.

Four places where the frozen programs say less, or more, than the prereg asks. No verdict depends on
them:
- **The N of a group's largest regret.** §6 wants it named, and wants regret again without N ≤ 64.
  The report names it over all N, but not on the lines of §6 above. `recheck.py` prints it.
- **An empty 𝒩 of the gate** has zeros for its nine conditions, not NA. The verdict is "gate fail",
  as it should be. No valid session leaves 𝒩 empty; a void attempt's own report could.
- **An empty 𝒩_G in test-B's confirmation** has the interval 0 to 0. The verdict is right there too.
- **An excluded length without a row** in the gate's times table is not listed. `fcp_read` always
  writes the row.
