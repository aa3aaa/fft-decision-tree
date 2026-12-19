# The fits: the Stage A prior, NNLS, ridge, folds and merges

Status: **PR C of M4: the six fits are made (§6).** This page covers the fitting procedure and the
Stage A prior's rule, both fixed before Stage A ran and before any fit, Stage B's training sample
(§4) and the fits. The tools that time the sample and fit it are `fcp_stageb` and `fcp_fit`
([stage-b.md](stage-b.md)).

- Sources: `docs/plan.md` §3 (Calibration), `docs/prereg.md` §5 (Fits, B1′-fit), the M4 design.
- Code:
  - `model/linalg.*`: Householder reduction, NNLS, singular values, VIFs;
  - `model/fit.*`: the procedure;
  - `bench/prior.*` and `fcp_prior`: the Stage A prior.
- Tests: `tests/fit_test.cpp` and `tests/prior_test.cpp`.

Nothing here times anything. The fits read times that Stage A and Stage B wrote.

## 1. What is fitted

B2's prediction is Σ θ_f · φ_f over 41 features (`docs/planners/b2.md` §2), with every θ_f ≥ 0. There
are six fits, three of each kind:
- **B2_f**, for f = 1, 2, 3: all 41 coefficients, with seed FCPFIT0f.
- **B1′-fit_f**: the 26 coefficients B1′-fit keeps (b2.md §3). Every other coefficient is fixed
  at 0. The fit uses seed f's plans, weights, folds and λ grid.

Both kinds run the procedure of §3. In code, `fit_input::free` marks the fitted coefficients.

## 2. The Stage A prior

Each fit's ridge pulls its coefficients toward their Stage A values (`docs/prereg.md` §5).
`docs/stage-a.md` leaves "which cases set it, and how" to this PR. **The rule:**

1. **Rows.** Every plan case of the Stage A grid that the run timed and did not mark missing gives
   one row: 723 plan cases in a complete run. The 36 machine loops have no plan, so they have no
   features and take no part.
2. **Features.** A row's features are those of the case's own plan: `plan_of`, then `features_of`
   with the constants the bend-point rule gives (below). **Time:** the case's T from `cases.tsv`,
   in ns per call.
3. **The fit.** θ0 is §3's fit with no prior, λ = 0 and no merge. That is the weighted NNLS of the
   rows, each case its own group, so every case weighs the same in relative error.
4. **Refusal.** `fcp_prior` refuses an incomplete run, one with more than 25% of its 759 cases
   missing (`docs/stage-a.md`, "The run of record"). It writes θ0 as a θ file, the format
   `fcp_explain` reads.

**The memory levels: the bend-point rule.** `docs/plan.md` §3 (Memory) has the two levels of the
memory features, T₁ and T₂, "fixed from bend points in the bandwidth sweep". The author chose to
follow it on 9 Dec, before Stage A's run of record, and this rule was committed before any Stage A
result was read. `fcp_prior` applies it before the fit (`bench/bends.hpp`):
1. **Cases.** The `bw.copy` cases that the run timed and did not mark missing: 61 in a complete
   run, with footprints from 2 KiB to 64 MiB. A case's footprint is the one the features compare
   with T₁ and T₂ (`footprint_of`): 32 bytes per element, for IN and OUT. Stage A times them in 3
   groups of 21, 20 and 20 cases (`docs/stage-a.md`): a group's cases are timed together, in a
   fresh shuffled order in each of the 11 rounds, and the groups at different moments of the run.
2. **Breaks.** A break lies between two neighbouring footprints of those cases, both of one timing
   group. Its value is their geometric mean, rounded down, so every case stays on its side.
   Between two groups, a step and the groups' scales (item 4) are one model, and the fit could
   take either, so no break lies there (at 70 KiB and 2.2 MiB in a complete run).
3. **Windows.** T₁'s break must have a value from 96 KiB to 256 KiB, and T₂'s from 2 MiB to
   32 MiB. That is within two octaves of b2.md's 64 KiB and 8 MiB, except that T₁ does not go below
   96 KiB. Below it a copy's time is mostly its call, so a change in the call's cost reads as a
   rise per element. An L1 edge below 76 KiB keeps b2.md's 64 KiB. One from 76 KiB to 90 KiB, of
   +30% or more, is caught at the window's first break (99 KiB), a grid step high: the median of
   3 lets one stepped case lie below a break. So T₁'s break is an L1 edge and T₂'s an L2 one, as
   plan.md's "β_level − β_L1" has them.
4. **Fits.** For each choice of a break in T₁'s window or none, and a break in T₂'s window or
   none, that leaves at least 4 cases on each side of each break: the cases' own features with the
   two values as T₁ and T₂ (for a COPY these are `op`, `move`, `bytes.l2` and `bytes.dram`; a level
   with no break is above every case), with θ ≥ 0, and one scale h for each timing group but the
   first, whose h is 1, from 1/1.3 to 1.3. The fit minimises the sum over the cases of
   (model / time − h)², h being the case's group's. With every h at 1 that is θ0's fit: squared
   relative error, every case weighing the same. A group timed at another moment, off by a common
   factor, is put back on the first group's scale.
   - The fit is exact: one NNLS for each face of the box of scales (each scale free, or at either
     bound: 9 faces for 3 groups), the least of those whose free scales lie in the box.
   - The bounds keep a scale from taking up a step that no window holds, such as +150% at
     512 KiB: that leaves `op`'s θ, and so the cases' rise (item 5), wrong.

   The choice with the least rms error wins. A complete run has 7 × 16 = 112 choices. A choice
   without a break never fits better than one with it, so "none" wins only when a window has no
   break with 4 cases on each side, say because a group of cases is missing. The other level is
   then still found.
5. **Clear steps.** A break is clear when the cost per element rises across it by at least 10%,
   both in the fit and in the cases themselves:
   - the fitted step: at T₁, `bytes.l2`'s θ times the 32 bytes per element over `move`'s θ; at
     T₂, `bytes.dram`'s θ times them over `move`'s θ plus `bytes.l2`'s;
   - the cases' rise: the 3 cases just below the break and the 3 just above it all lie within two
     octaves of it, and the median of (time × h − `op`'s θ) / elements over those above is at
     least 10% more than over those below. A median of 3 is one case's own value, so a step must
     hold for 2 of the 3. When those cases are of two groups and either group's scale is at a
     bound, the rise is 0: that group may be further apart than the bound, and the rest would
     read as a rise.
6. **Levels.** A level whose break is clear takes its value; any other keeps b2.md's value,
   64 KiB or 8 MiB. So T₁ < T₂ always.

Fits tie when a level's θ is 0: then every break of that level gives the same fit, to the last
bit. The first in order wins (T₁'s break, then T₂'s, smaller first, "none" last). Such a break is
never clear, so the order only decides which break the report names, never the constants.

H, S_conf and S_page are not set from Stage A. plan.md ties H to "½ L1", a size of the chip, and
S_page is the page size: neither is a bend of the bandwidth sweep. They keep b2.md's values.

The author confirmed the rule's choices that need no data on 10 Dec, before Stage A's run of
record: the two windows, the 10% threshold, the scales' bound of 1.3, and H, S_conf and S_page
kept at b2.md's values.

**One set of constants for every tool.** The constants are `feature_params`' defaults
(`planner/features.hpp`), which every tool uses and `model-v1` freezes. `fcp_prior` prints the
rule's T₁ and T₂, and writes θ0 only when they equal those defaults. Otherwise it exits with code 3
and writes nothing: the defaults are then set to the rule's values in a commit, and `fcp_prior` is
run again. The rule falls back to b2.md's values themselves, not to the defaults, so it gives the
same constants before and after that commit. θ0's file names the constants in a comment.

**Why this rule.** The memory features charge an op's moved bytes at a step in its footprint, so
the rule fits that step to the plainest case of it: a copy, whose time is its dispatch, its
elements and its excess bytes. A first version searched every footprint and let a lone step be
either level. An adversarial review showed made-up curves on which it went wrong:
- ±3% of noise, or an uneven cost of small copies, gave a "clear" T₁ of 4 to 9 KiB on a flat
  curve, where a copy's time is mostly its call;
- a third level, such as a system-level cache inside the sweep, could move T₁ to 18 MiB;
- a softened L1 edge could put T₂ below 1 MiB.

The windows removed these. A second round of the same review found two more:
- with a group of cases missing (61 `bw.copy` cases in three groups, and a run that drops one is
  still complete), the windows could leave no pair at all, so a clear L1 edge was thrown away; or
  T₁ was put beside the gap, where no case shows an edge;
- one step between the windows, at 512 KiB or 1 MiB, became two clear levels, the fit sharing it
  between the top of T₁'s window and the bottom of T₂'s.

Letting a level have no break, and asking the cases themselves to show the rise, removed both. A
third round found that near the bottom of T₁'s window, where a copy's time is mostly its call, a
disturbance read as a rise per element. With a modest L1 edge (+15%), T₁ went just below it. This
was a wrong level, not a fallback:
- a jump of 12 ns or more in a copy's call cost from n = 1218 (38 KiB) to 3444 on;
- 2 or 3 neighbouring cases 10% to 40% slow.

Checking for the disturbance Stage A can really have showed a fourth: a whole timing group 10%
slower or faster than the others put a level at the group's edge (70 KiB or 2.2 MiB), even on a
flat curve. The cases' rise judged by one group's cases alone, and T₁'s window from 48 KiB, removed
all of these.

A fourth round found that judging by one group's cases alone threw real edges away, and once put a
level in the wrong place:
- one case missing beside the L1 edge, which has only 3 cases of its group below it, lost even a
  +80% edge;
- a group 15% to 20% slower or faster made the fit prefer the break between groups, where no rise
  can be judged, and a +15% or +30% L1 edge fell back;
- with ±3% noise, a group 10% faster put T₁ one grid step high in 9 of 600 noise streams.

Putting each group back on one scale in the fit, with no break between groups, lets the rise be
judged on rescaled cases of any group, and removed all three. That made the breaks from 48 KiB to
96 KiB judgeable, where a jump in the call's cost read as a level, so T₁'s window now starts at
96 KiB. And the scales are bounded: unbounded, they took up a +150% step at 512 KiB and left a
level at 235 KiB.

A fifth round checked the fit against a brute-force search over the box of scales (it agrees to 4
digits, with scales free, at a bound, or one of each), and found one wrong level: a group more
than 30% apart from its neighbour, from a step of +50% or more at 2.2 MiB or the last group timed
50% slow, put T₂ at 2.6 MiB. Its scale stopped at the bound, and the rest read as a rise across
the two groups. A rise across two groups now counts only when neither scale is at a bound.

On made-up curves the rule now gives (the copy's call 40 ns, its elements 0.05 ns each below the L1
edge):
- **Noise.** Flat curves with ±2%, ±3%, ±5%, ±8% or ±10% noise give no level in any of 60
  noise streams each.
- **Planted steps.** Steps at the L1 and L2 edges under ±3% noise are found exactly in 20 of 20
  streams, for +80% and +150%, +25% and +40% with a third level, +20% and +30%, and +15% and
  +15%.
- **A third level.** With +40% just above 32 MiB, T₁ stays exact. T₂ stays at the L2 edge when
  that edge's step is +40% too, but moves to the top of its window (about 29 MiB) when it is only
  15%: the model has one level above L1's, and the fit puts it where the cost rises most.
- **A missing group.** With the last group missing, T₁ is exact and T₂ keeps 8 MiB. With the
  middle one missing, T₁'s window has no break, so T₁ keeps 64 KiB; the L1 edge, now between the
  other two groups, is taken up by their scales, and T₂ is exact (for an L1 edge up to +80%; at
  +150%, past the scales' bounds, T₂ keeps 8 MiB too). With the first one missing, T₁ is one grid
  step high (140 KiB, not 117 KiB): there are only 3 cases below the edge.
- **A group timed apart.** Any one group from 20% faster to 25% slower (9 offsets) gives no level
  on a flat curve, and every level exactly with a +15%, +30% or +80% L1 edge. With ±3% noise and
  a +15% edge too, in 70 of 70 noise streams.
- **One missing case.** Any one of the 4 cases on either side of the L1 or the L2 edge missing:
  the level is kept, between the cases left on each side.
- **Call-cost jumps.** Jumps of 4 to 30 ns, from 8 places between 38 KiB and 152 KiB. With a
  +15% L1 edge, 27 of 48 are exact, 19 fall back and 2 are one grid step low (99 KiB): jumps of
  20 and 30 ns at 108 KiB, 9% and 14% of the copy's time there. With +30%, 1 of 48 falls back;
  with +80%, none. At 0.1 ns per element none is wrong (10 of 48 fall back with +15%); at
  0.25 ns, all 96 are exact.
- **Slow neighbours.** Clusters of 2 or 3 neighbouring cases 10% to 40% slow, at 6 places: with
  a +80% L1 edge T₁ is always exact. With +15%, 14 of 24 are exact and 9 fall back: every
  cluster from 64 KiB to 90 KiB, and one 40% slow from 45 KiB to 64 KiB. One is a grid step high:
  3 cases 40% slow just above the edge (152 KiB to 215 KiB) give 140 KiB. Clusters from 2.4 MiB
  and from 4 MiB keep T₂ exact; 40% slow, they make T₁ fall back.
- **Steps outside the windows.** A step between the windows, below T₁'s or above T₂'s gives no
  level, except one just above T₁'s top (300 KiB), caught at the top, and one of +30% or more
  from 76 KiB to 90 KiB, caught at the bottom (99 KiB). Steps of +50%, +150% and +300% from
  384 KiB to 609 KiB, with and without ±3% noise, give none in 99 of 99.
- **Steps between groups.** A lone step of +15% to +200% at 70 KiB or 2.2 MiB, or one group 50%
  to 100% slower than the others, gives no level. With a real +15% L2 edge, the last group 50%
  slow leaves T₂ exact; 70% slow, T₂ keeps 8 MiB.
- **A softened L1 edge.** A +60% edge softened over 1 to 4 octaves gives a T₁ near the ramp's
  middle or at the top of its window, with T₂ exact. A +30% or +40% edge does too over 1 or 2
  octaves; over 3 or 4 its rise across any 3 cases is under 10%, and T₁ keeps 64 KiB.

**Why a fit, and not one case per coefficient.** Every Stage A case mixes several features. A
codelet case pays its invocations, its calls and, at L2 and DRAM, its excess bytes. A strided
copy pays its dispatch, its moves and its stride class. Solving all cases together is the only
way to read each coefficient in the model's own terms.

**The design is well conditioned.** Computed from the plans alone (no time is needed for this):
- every one of the 41 features is present in at least 8 cases;
- with unit columns, under a plausible θ, the condition number is 32;
- the largest VIF is the twiddle count's, 184. That count is close to (r − 1) per invocation of a
  twiddled codelet, and only the trivial twiddles set it apart.
So the NNLS solution is unique. A test plants a θ, writes the 759 rows as `fcp_micro` writes them,
and gets the planted θ back to 1e-4.

**No merges in the prior.** A merge ties coefficients by their priors' ratio, and the prior has no
prior, so its merges would have ratio 1: they would equate coefficients in unrelated units. A
prototype with merges, on exact times from a planted θ, did two:
- the twiddle count (per multiplication) with the radix-3 twiddled codelet (per invocation);
- the table bytes with `cmul` (VIF 27: Stage A's CMUL cases always read a table of n entries).

It missed the planted θ by 2.7% rms. Without merges the design determines every coefficient, as
above.

**Where the prior is used.** Apart from T₁ and T₂ (above), no Stage A value chooses a feature or a
grid point (`docs/stage-a.md`).
The prior enters the fits only as the ridge's target and the merges' ratios. Outside the fits it has
one use: it ranks half of Stage B's top 16 plans (§4).

**On run 1.** `fcp_prior` was built from `main` at `5535a06` and read Stage A's run of record
(`docs/stage-a.md`, Run 1). Its output is `results/dev/stage-a-prior/`: `theta0.txt` and
`report.txt`, its standard output. It exited 0.

The bend-point rule used 59 of the 61 `bw.copy` cases. The two missing ones, at 54 and 64 MiB
footprints, lie above T₂'s window. The groups' scales were 1, 0.980 and 0.917, none at a bound.
- **T₁:** the best break was at 166 KiB, between footprints of 152 and 181 KiB. There was no step:
  the fitted step was 0 and the cases' rise −0.1%.
- **T₂:** the best break was at 7.3 MiB, between 6.7 and 8.0 MiB. The cases rose 11.0%, but the
  fitted step was 4.4%, under 10%, so the break is not clear.

Both levels keep b2.md's 64 KiB and 8 MiB. Those are `feature_params`' defaults already, so no
commit changed them and `fcp_prior` wrote θ0 on its first run. θ0 rests on 685 of the 723 plan
cases, with a condition number of 51.4 and an rms relative error of 24.7%.

Group 42's radix-16 codelets are all missing, so `k.r16.notw` rests on 2 cases and `k.r16.twin` on
3. Four coefficients are 0: `scalar`, `index.far`, `tlb` and `twiddle` (VIF 350, beside the
twiddled codelets).

## 3. The fit

The input is the timed plans: one row per plan, with its length N, its features φ and its time t
(ns per call).

1. **Weights.** Row i of length N has weight w_i = 1 / (c_N · t_i²), where c_N is the number of
   rows of N. So the fit minimises, over the lengths, the mean squared relative error of each.
   Every length weighs the same, whatever number of plans it has: a test repeats one length's
   rows and the fit does not move.
2. **No data.** A fitted coefficient whose feature is 0 in every row keeps its prior. A coefficient
   that is not fitted is 0.
3. **Condition and VIFs.** These are computed on the weighted design with unit columns, before any
   merge and after the last. The VIF of a column is 1/(1 − R²), with the uncentred R² of that column
   on the others, since the model has no intercept.
4. **Merges** (`docs/plan.md` §3: "any group with VIF > 10 is merged"). While the largest VIF is
   above 10:
   - **The worst group** is the one with the largest VIF; a tie goes to the lower index.
   - **Its partner** is the group with the largest coefficient, in absolute value, when the worst
     group's unit column is regressed on the others' unit columns. That is the group that carries
     most of it. The smallest angle would be the wrong rule: on Stage A's design it paired the
     twiddle count with the scalar-loop term, whose column is merely dense. A test builds that
     shape and checks that the regression partner is taken.
   - **The two become one coefficient**, θ_f = c · ratio_f for each member f, with the members'
     priors as ratios. So the data fix c, and the prior fixes the split. A member whose prior is 0
     stays 0. If every member's prior is 0, the members are equal.
5. **The ridge.** For a given λ, c is the NNLS solution of the weighted rows plus one ridge row per
   fitted feature f, √λ · D_f · (θ_f − θ0_f), with D_f the length of f's weighted column over the
   fitting rows. So λ has no unit: a relative change δ of θ_f from θ0_f > 0 costs λ · δ² times
   the squared length of f's weighted term at the prior, ‖D_f θ0_f‖².
6. **λ by grouped cross-validation.**
   - **The grid:** 0, then 10^(k/2) for k = −12 to 4 (1e-6 to 100), 18 values.
   - **Five folds of lengths.** For each class in the bootstrap's order (pow2, smooth, coprime,
     prime_smooth, prime_rough, large_pf), its train lengths, ascending, are shuffled by
     SplitMix64(seed) as `tools/gen_lengths.py` shuffles. They are then dealt to the folds in turn,
     the turn carrying on from class to class. Every fold gets every class, and each fold holds 32
     of the 160 train lengths.
   - **Each λ is scored** by the held-out weighted squared error, summed over the folds. The least
     wins; a tie goes to the larger λ.
   - The seed is the fit's, as the prereg says. A fresh generator is used for the folds, so they do
     not depend on how many draws the sample takes.
7. **The final fit** uses every row at the chosen λ.

**NNLS** is Lawson and Hanson's active-set algorithm (1974, chapter 23). Columns are scaled to unit
length inside it, and the problem is first reduced by Householder QR to as many rows as
coefficients. A coefficient that cannot enter by rounding is set aside until x moves, as their
algorithm does.

Its tests:
- the brute-force optimum over every subset of columns, on 300 random problems with badly scaled,
  repeated and zero columns;
- the optimality conditions on 100 problems of up to 40 columns;
- exact recovery.

## 4. The training sample

The design agreed on 7 Dec: 32 plans per train N per seed, 11 rounds.
- **16 top plans**, the same for every seed. `docs/plan.md` §3 has "B1′/B2-prior top-16". The M4
  design has "top-16 by the B1′ and the Stage A prior".
- **10 one-edit neighbours** of those, seeded. The author chose on 9 Dec what an edit is
  (decision 2): one subtree of a top plan redrawn uniformly from the trees its place takes, with
  three rules ([planners/neighbours.md](planners/neighbours.md)).
- **6 random plans**, seeded. `docs/plan.md` §3 has "20% uniformly random plans", and the 7 Dec
  design drew a tree of the whole space with the plan space's own draw
  (`docs/planners/plan-space.md` §4). The draw built on 9 Dec takes the root's kind first, then a
  tree of that kind, as plan.md §4 words the audit sample, because by tree 27 train lengths gave
  no plan. The author confirmed this and the draw's other rules on 9 Dec
  ([planners/random-plans.md](planners/random-plans.md)).

`fcp_sample` writes each seed's 32 plans of every train N as the plan list `fcp_fit` reads, and
the three seeds' plans, each once, as the list `fcp_stageb` times
([planners/sample.md](planners/sample.md)). The lists of record, drawn from θ0's top 16 on 15 Dec,
are in `results/dev/stage-b-sample`.

**The top 16** (the author's decision of 8 Dec, before Stage A's run of record). For each train N,
out of place:
1. **8 by B1′:** the 8 plans with the least B1′ op count.
2. **8 by B2 under the prior:** the 8 plans with the least B2 prediction under θ0, the θ file
   `fcp_prior` writes from Stage A's run of record, among the plans not taken in step 1.
3. **Ties** in either ranking go to the plan of lower rank in `plan_space` (`plan_space::rank`).

`fcp_top16 --theta FILE --out FILE` writes them for every train N, as a plan list for `fcp_stageb`:
an exact best-first search over the plan space, once by B1′'s count and once by B2's prediction
([planners/top-plans.md](planners/top-plans.md)). Two trees with the same plan bytes are one plan,
and step 2 passes over the plans step 1 took by their bytes. It ran on θ0 on 15 Dec, and the list
is in `results/dev/stage-b-top16` ([planners/top-plans.md](planners/top-plans.md) §5).

This keeps plan §3's wording, "B1′/B2-prior top-16". The fit has to be accurate where B2 will
choose, because a planner that takes the least prediction is drawn to the plans whose time the
model underestimates. θ0 is the best estimate of this machine before Stage B, so its top plans are
the nearest to B2's choices. Two other rankings were set aside:
- **B1′'s op count alone:** it cannot see strides or memory traffic, and it ties a great deal;
- **B1′ and B2 under a θ fixed in code before Stage A:** the same split, but the θ is a guess.

The rank depends only on a plan's features, not on its Stage B time, so ranking by θ0 does not bias
the fit. `docs/stage-a.md` was changed in the same commit to allow this use of the prior.

**The feature constants.** The author decided on 9 Dec that Stage A sets T₁ and T₂ by the
bend-point rule of §2, and that H, S_conf and S_page keep b2.md's values. The top 16, the random
plans and the neighbours are made after θ0, so they use the constants `fcp_prior` accepted.

## 5. Tests

`tests/fit_test.cpp` (17 tests, under 0.1 s) uses synthetic rows only. It reads the classes of the
train lengths, for the folds:
- the linear algebra: the reduction keeps the objective; NNLS (above); singular values, the
  condition number and VIFs against known values; a dependent column is inflated without bound;
- the folds: 32 lengths each, with every class, and the same for any input order; the deal is the
  shuffle of `tools/gen_lengths.py`;
- the fit:
  - exact recovery with a wrong prior at λ = 0;
  - recovery within 5% under 2% noise;
  - a huge λ gives the prior;
  - cross-validation takes some prior when it is right and the data are noisy, and none when it is
    far off;
  - per-length weights;
  - scaling times and priors scales θ;
  - fixed and unseen coefficients;
  - merges: ratios, zero priors, the partner rule;
  - refusals.

`tests/prior_test.cpp` (3 tests, about 2 s) is macOS only, like the harness. It runs on Stage A's
real grid, with made-up times:
- the planted θ comes back;
- missing and absent cases are left out, in grid order;
- the 25% rule;
- a file of another grid, a repeated or unknown case, and a timed case without a positive T are
  refused.

`tests/bends_test.cpp` (24 tests) checks the bend-point rule the same way, on Stage A's real grid
with made-up `bw.copy` times. It is macOS only too:
- the footprints of the 154 bandwidth cases, and that `bytes.l2` is charged exactly above them;
- a three-level curve gives both levels exactly, with the steps and θ planted;
- a flat curve, steps under 10% and a step down keep b2.md's values;
- a step at each of the 60 breaks is found exactly when it lies in a window and not between two
  groups (6 breaks of T₁'s window and 15 of T₂'s), and no level leaves its window;
- a step an octave or more outside both windows gives no level;
- each timing group 10% or 20% slower or faster, with and without ±3% noise, is put back on
  scale: no level on a flat curve, and both levels exact;
- a group 40% slower or faster has its scale stop at a bound, which the report names, and a +150%
  step at 512 KiB under noise is not taken up by the scales;
- a step between two groups, or the last group 50% or 100% slow, gives no level;
- any one of the 4 cases on either side of either edge missing keeps the level;
- the rise is a median of 3 near cases: one fast or slow case among them does not change it, and
  cases beyond two octaves cannot judge; it is judged on times put back on one scale;
- a third level does not move T₁;
- noise on a flat curve and uneven small copies give no level; noise and outliers do not move
  real levels;
- each missing group leaves the other level, and a gap places no level;
- a smooth ramp, missing cases, too few cases, at least 4 cases a side;
- the report, and rows refused as the prior refuses them.

Each of these changes to the rule makes some of them fail:
- every step clear;
- T₁'s window opened down to 2 KiB or 48 KiB, or up to 512 KiB;
- 3 cases a side for the fits;
- T₂'s step taken over `move` alone;
- a break's value taken as its lower footprint;
- the cases' rise not asked for, taken from cases up to three octaves away, over 2 cases a side,
  as a mean, without taking `op`'s θ off, or on the times as timed;
- T₂ made to have a break;
- no scales for the groups, or scales without bounds;
- a rise across two groups counted with a scale at its bound;
- breaks between two groups.

The order that breaks a tie is not tested: it never changes the constants. With
`feature_params`' defaults set to a rule's values, as the commit after Stage A will set them, all
24 still pass.

## 6. The six fits

On 20 Dec 2026 `fcp_fit` read Stage B's run 3, both parts ([stage-b.md](stage-b.md) §12), with the
lists of record (§4) and θ0 (§2). Its output is `results/dev/stage-b-fits/`: `b2_F.txt` and
`b1fit_F.txt` for F = 1 to 3, and `report_F.txt`, its standard output. The tool was a `release`
build of the sources of `39438ba`. Each run exited 0.

| Fit | Plans | λ | Condition number, before and after merges | rms relative error | Held-out rms |
|---|---|---|---|---|---|
| B2_1 | 5 058 | 0.1 | 112, 14.0 | 9.8% | 10.6% |
| B2_2 | 5 059 | 0.1 | 112, 14.0 | 9.9% | 10.5% |
| B2_3 | 5 058 | 0.1 | 113, 14.0 | 9.8% | 10.7% |
| B1′-fit_1 | 5 058 | 0.032 | 7.1, no merge | 19.5% | 20.6% |
| B1′-fit_2 | 5 059 | 0.032 | 7.1, no merge | 19.5% | 20.3% |
| B1′-fit_3 | 5 058 | 0.1 | 7.1, no merge | 19.6% | 21.1% |

Each seed's list has 5 120 plans. The held-out rms is the square root of the cross-validation error
over the 160 lengths, at the λ chosen; since that λ was chosen by it, it is slightly low. On the
same rows θ0, with no fit, has 15.2 to 15.4%.

- **Merges.** All three B2 fits made the same four: `twiddle` with `k.r3.twin`, `index` with
  `staged`, `table.bytes` with `stride.4`, and those two with `generic.elems`. Inside a merged
  group the prior fixes the split (§3), so those coefficients are not separate findings.
- **Zeros.** In every B2 fit `twiddle`, `tlb` and `k.r8.notw` are 0. The first two were 0 in θ0,
  and `twiddle` is merged, so it stays there. `k.r8.notw`, the radix-8 pass with no twiddles, had
  1.76 ns in θ0.
- **The seeds agree.** The largest difference between two B2 fits is 9%, in `index.far`, whose
  prior is 0.
- **Where B2 is worst: powers of two.** The rms of ln(B2_1's prediction / T) is 0.22 over the 8
  train lengths of that class, and 0.07 to 0.11 in each of the other five.

**Checks**, by scripts kept outside the repository:
- the status of all 10 130 plans and the T of the 9 947 timed ones, worked out again from the two
  ledgers: every one agrees with `cells.tsv`;
- the six fits, done again from §3's text in plain Python, with the normal equations in place of
  QR: the same merges and the same λ, and every coefficient within 3 parts in 10¹³. The features
  came from this repository's code, so this does not check them.

**A first look, not a result.** Take the timed plans of Stage B's list at each train length and let
each fit pick the one it predicts fastest. B1′-fit's pick is 2.5 to 2.7% slower than B2's on average
(standard error 0.6%): the same plan at 103 or 104 lengths, B2's faster at 43 or 44 and slower at 12
to 14. For fit 1 the gap is largest at powers of two, 17% over their 8 lengths. These are the plans
and times the fits were made from, and a planner's own choice need not be among them, so this says
nothing yet about test lengths.
