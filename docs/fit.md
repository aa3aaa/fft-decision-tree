# The fits: the Stage A prior, NNLS, ridge, folds and merges

Status: **PR C of M4, second part.** This page covers the fitting procedure and the Stage A prior's
rule, both fixed before Stage A has run and before any fit. Still to come: Stage B's training
sample (§4) and the fits themselves. The tools that time the sample and fit it are `fcp_stageb`
and `fcp_fit` ([stage-b.md](stage-b.md)).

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
   with T₁ and T₂ (`footprint_of`): 32 bytes per element, for IN and OUT.
2. **Fits.** For every pair of footprints F₁ < F₂ of those cases that leaves at least 4 cases at
   or below F₁, 4 between them and 4 above F₂: the cases' own features with T₁ = F₁ and T₂ = F₂
   (for a COPY these are `op`, `move`, `bytes.l2` and `bytes.dram`), fitted as θ0 is. The pair
   with the least rms relative error wins, and a tie goes to the smaller F₁, then the smaller F₂.
   A complete run has 1 275 such pairs.
3. **Clear steps.** A break counts when the fitted cost per element rises across it by at least
   10%. If `move`'s θ is 0, neither counts.
4. **Values.** A break's value is the geometric mean of the footprints on its two sides, rounded
   down, so every case stays on its side.
5. **Levels.**
   - Both breaks clear: T₁ is the lower one's value, and T₂ the upper one's.
   - One clear: its value is T₁ if it is below 2^19.5 bytes (the geometric mean of 64 KiB and
     8 MiB), and T₂ otherwise. The other level keeps b2.md's value.
   - Neither clear, or too few cases for a pair: both keep b2.md's values, 64 KiB and 8 MiB.

   So T₁ < T₂ always.

H, S_conf and S_page are not set from Stage A. plan.md ties H to "½ L1", a size of the chip, and
S_page is the page size: neither is a bend of the bandwidth sweep. They keep b2.md's values.

**One set of constants for every tool.** The constants are `feature_params`' defaults
(`planner/features.hpp`), which every tool uses and `model-v1` freezes. `fcp_prior` prints the
rule's T₁ and T₂, and writes θ0 only when they equal those defaults. Otherwise it exits with code 3
and writes nothing: the defaults are then set to the rule's values in a commit, and `fcp_prior` is
run again. θ0's file names the constants in a comment.

**Why this rule.** The memory features charge an op's moved bytes at a step in its footprint, so
the rule fits that step to the plainest case of it: a copy, whose time is its dispatch, its
elements and its excess bytes. Fitting `op` together with the levels keeps the per-call cost of
the small copies from passing for a step. The tests' made-up curves show what the rule does:
- exact levels are found where they are;
- ±3% noise with two cases at 1.6 times their time does not move them;
- steps under 10%, and steps down, keep b2.md's values;
- a smooth ramp gives two levels, in order.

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

## 4. The training sample (top 16 and random plans built; neighbours not yet)

The design agreed on 7 Dec: 32 plans per train N per seed, 11 rounds.
- **16 top plans**, the same for every seed. `docs/plan.md` §3 has "B1′/B2-prior top-16". The M4
  design has "top-16 by the B1′ and the Stage A prior".
- **10 one-edit neighbours** of those, seeded.
- **6 random plans**, seeded. `docs/plan.md` §3 has "20% uniformly random plans", and the 7 Dec
  design drew a tree of the whole space with the plan space's own draw
  (`docs/planners/plan-space.md` §4). The draw built on 9 Dec takes the root's kind first, then a
  tree of that kind, as plan.md §4 words the audit sample, because by tree 27 train lengths gave
  no plan. The author confirmed this and the draw's other rules on 9 Dec
  ([planners/random-plans.md](planners/random-plans.md)).

**The top 16** (the author's decision of 8 Dec, before Stage A's run of record). For each train N,
out of place:
1. **8 by B1′:** the 8 plans with the least B1′ op count.
2. **8 by B2 under the prior:** the 8 plans with the least B2 prediction under θ0, the θ file
   `fcp_prior` writes from Stage A's run of record, among the plans not taken in step 1.
3. **Ties** in either ranking go to the plan of lower rank in `plan_space` (`plan_space::rank`).

`fcp_top16 --theta FILE --out FILE` writes them for every train N, as a plan list for `fcp_stageb`:
an exact best-first search over the plan space, once by B1′'s count and once by B2's prediction
([planners/top-plans.md](planners/top-plans.md)). Two trees with the same plan bytes are one plan,
and step 2 passes over the plans step 1 took by their bytes. It waits for θ0.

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

`tests/bends_test.cpp` (13 tests) checks the bend-point rule the same way, on Stage A's real grid
with made-up `bw.copy` times. It is macOS only too:
- the footprints of the 154 bandwidth cases, and that `bytes.l2` is charged exactly above them;
- a three-level curve gives both levels exactly, with the steps and θ planted;
- a flat curve, steps under 10% and a step down keep b2.md's values;
- a lone step is T₁ or T₂ by where it is, and T₁ < T₂;
- noise and outliers, a smooth ramp, missing cases, too few cases, at least 4 cases a side;
- the report, and rows refused as the prior refuses them.
