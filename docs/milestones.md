# Milestones

What each milestone of [plan.md](plan.md) §6 delivered, and when. The README has the short version.

The plan's hours are human-effort estimates. This work is agent-driven, so its only measure is
wall-clock time, given below for each milestone. The estimates for M3 to M5 are left as they are.

## M0: setup (26 Nov 2026, `v0.0`)

The repository, the CMake presets, CI and the scripted checks, after three adversarial review
rounds; what they left open is in [known-gaps.md](known-gaps.md). It took about 6 hours.

## M1: the core and Cooley-Tukey (26 Nov to 2 Dec, `v0.1`)

Plan format v1 with its executable specification (`tools/fmt_model.py`), the verifier and the
executor, the generated codelets with their footprint table and its monitor test, the Stockham
Cooley-Tukey planner, the double-double reference, the property tests, the load-and-execute fuzz
target and the benchmark harness.

The evaluation was pre-registered first: the tag `prereg-v1` was pushed before the harness timed
anything ([prereg-provenance.md](prereg-provenance.md)). The departures since, among them per-length
test-runner durations of test lengths, are in [prereg-deviations.md](prereg-deviations.md).

The exit criteria are met:

- every 7-smooth N ≤ 4096 is within the hard error bound 8·u·L;
- every out-of-place codelet but one pair is vectorised, with `.2d` instructions in the release core
  (checked in CI by `tools/check_vectorised.sh`);
- the harness's A/A precision is within 1%.

The last one took seven attempts, all kept under `results/dev/`, and most of M1's time went into
waiting for them on a quiet machine.

1. The first found a harness bug, since fixed.
2. The second never got past its preflight.
3. The third to fifth, on 28 Nov, kept 6, 0 and 9 of their 69 lengths, because half to two thirds of
   their batches ran more than 2% off the preflight's 4.41 GHz P-core frequency, even on an idle
   machine on AC power.
4. The sixth, after deviation 4 put a 100 ms spin before every timed batch, kept 55 and still failed
   coverage. A diagnostic on 1 Dec ([clock-diag-2.md](clock-diag-2.md), `results/dev/clock-diag-2`)
   lost no top-band length to the clock with the battery full and idle, so deviation 5 made an idle
   battery part of the preflight. That charging caused the earlier losses is not shown.
5. The seventh, on 2 Dec (`results/dev/m1-aa-7`), the last that deviation 4 allows, kept 68 of its
   69 lengths: mean |a| is 0.28%, with a 95% CI upper end of 0.36%.

## M2: all four algorithms (28 Nov to 3 Dec, partly beside M1, `v0.2`)

The tree IR and its validator, the direct DFT, exact operation counts, and C++ planners for
Good-Thomas, Rader and Bluestein, each checked against its Python model. The composer lowers a tree
of any of them nested in any other ([lowerings/composition.md](lowerings/composition.md)). Plan
format v1 was frozen.

Three baseline planners:

- **B0**, the group report's decision tree ([planners/b0.md](planners/b0.md));
- **B1**, which minimises that report's cost formulas as written ([planners/b1.md](planners/b1.md));
- **B1'**, which minimises exact operation counts ([planners/b1prime.md](planners/b1prime.md)).

The exit criterion is met: every N from 2 to 4096 and the stress lengths are within the bound, by
every family that applies and every baseline (`tests/exit_test.cpp`, run in full on arm64 and x86-64
for the tag).

M2's "context matters" test, a codelet at its in-parent strides against unit strides, is exploratory
and has run twice ([context-test.md](context-test.md)). Run 1 measured nothing: the Mac was too busy
in every round (`results/dev/m2-context-1`). Run 2, on 6 Dec, measured 296 of 308 passes
(`results/dev/m2-context-2`): a median ratio of 0.99 where both sides run the same code, and 1.66 on
first passes, where the code path changes.

## M3: the verifier complete (5 to 6 Dec, `v0.3`)

- z3 lemmas about the loader's bounds check, and tests of its arithmetic at small widths
  (`proofs/z3/`, `core_tests/test_corner.c`);
- the mutation sweep over the core's conditions ([mutation-sweep.tsv](mutation-sweep.tsv)) and the
  access monitor, which watches every load and store of the core;
- the structure-aware load-and-execute fuzz target, its replay under MSan and `-fbounds-safety`, and
  the control that switches off one rule at a time and requires the fuzzer to find it;
- the long fuzz run on 5 Dec ([results/fuzz/m3-campaign](../results/fuzz/m3-campaign/README.md));
- the rule witnesses, which switch off each test of the loader and ask the access monitor what the
  golden blobs do then ([rule-witnesses.tsv](rule-witnesses.tsv)): ten rules have a blob that
  would break the guarantee without them;
- the planner bug injection, which puts 20 bugs into the planner's lowerings one at a time
  ([planner-bugs.tsv](planner-bugs.tsv)): the core rejects the plans of 16 of them, every other
  plan they change gives a wrong answer that stays inside the guarantee, and the planner's own checks
  catch none of them;
- the guarantee document ([guarantee.md](guarantee.md)), and the threat model marked final.

[checks.md](checks.md) describes each check.

The exit criteria are met:

- every rule of the loader has a negative test: at least one of the 161 broken golden blobs, with
  the status it must get;
- every mutant of the sweep is killed or has a written reason: of 788, a named test kills 698, 4 are
  killed with some compilers only, and 86 have a reason;
- the long fuzz run gave 15.74 CPU-hours with 0 crashes, against at least 8.

Two items of the plan's §5 came after the tag:

- the cost of the `-fbounds-safety` build (item 5), timed on 27 Dec: a run takes 3.1 times as long
  and a load 5.6 times ([architecture-notes.md](architecture-notes.md) §4);
- CBMC's bounded proof of `fcp_load` (item 8), done on 6 Dec for blobs of at most 224 bytes
  (`tools/cbmc_load.py`). Its bound and what it leaves out are in
  [known-gaps.md](known-gaps.md).

## M4: the cost model and the gate (from 7 Dec, in progress)

The design and its three decisions (the prereg's full freeze list, Stage B at 32 plans per N per
seed and 11 rounds, rehearsal E1 on 16 train lengths) were agreed on 7 Dec. Done so far:

- the three harness gaps that [known-gaps.md](known-gaps.md) listed: every blob is read from a
  file before each of its batches, the m probe is in the ledger, and the fuzz launchers take the
  bench lock;
- Stage A's grids, committed on their own before any run ([stage-a.md](stage-a.md)), and
  `fcp_micro`, which times them: 759 cases in 48 groups, about 20 minutes on a quiet Mac. Its run
  of record ran on 14 Dec and timed 721 of the 759 cases ([stage-a.md](stage-a.md), Run 1).
- the cost model's features (41 coefficients in 9 groups), B2's DP over exact contexts with fixed
  point costs, B2⁻ and B1′-fit's structure, and `fcp_explain`
  ([planners/b2.md](planners/b2.md)). The additivity check holds on every plan of the prototypes
  and the tests, all on train lengths. The fits came later (below).
- the plan space: the counting DP, plan enumeration by rank and the uniform draw of
  `docs/prereg.md` §6 ([planners/plan-space.md](planners/plan-space.md)). B2's minimum equals the
  least prediction over every plan at twelve small train and unlisted lengths, in both
  placements, for six random θ.
- the fitting procedure and the Stage A prior's rule, before Stage A runs ([fit.md](fit.md)):
  weighted NNLS with a ridge toward the prior, λ by cross-validation over folds of lengths, the
  VIF > 10 merges, and `fcp_prior`, which fits θ0 to Stage A's own 723 plan cases. On run 1 the
  bend-point rule kept b2.md's T₁ and T₂, and θ0 is in `results/dev/stage-a-prior` (fit.md §2,
  "On run 1"). For Stage B's training sample:
  - `fcp_top16` finds its top 16 by an exact search over the plan space
    ([planners/top-plans.md](planners/top-plans.md)); it ran on θ0 on 15 Dec
    (`results/dev/stage-b-top16`);
  - `planner/random_plans.hpp` draws its random plans
    ([planners/random-plans.md](planners/random-plans.md)), by rules the author confirmed on
    9 Dec;
  - `planner/neighbours.hpp` draws its neighbours
    ([planners/neighbours.md](planners/neighbours.md)), by the rule the author chose on 9 Dec;
  - `fcp_sample` writes each seed's plan list and their union
    ([planners/sample.md](planners/sample.md)).
  Stage B's run 1 timed only 2 784 of the 10 130 plans, so it cannot be fitted
  ([stage-b.md](stage-b.md) §7). Flags 2 and 6 are at 10% from 16 Dec (§8). Run 2, on 18 Dec,
  timed 3 882: two of Spotlight's morning tasks lost 97 lengths to host load, as they had in run
  1 (§9). From 18 Dec, `fcp_stageb` times a length lost whole again after a wait for a quiet Mac
  (§10). Run 3, over the nights of 19 and 20 Dec, timed 9 947 (§12), and **the six fits are made**
  ([fit.md](fit.md) §6): on the training plans B2 is off by 10% rms and B1′-fit by 20%.
- the gate's analysis, ahead of the rest of PR E ([gate.md](gate.md)): the gate set, r, a, Δ and
  the class-stratified bootstrap of `docs/prereg.md` §5 in `fcp_gate`, a separate stdlib Python
  bootstrap that matches it bit for bit, and the three fixtures of §5 in CI (shared plans fail, a
  planted effect passes, the two bootstraps agree).
- the audit sample of `docs/prereg.md` §6, ahead of the rest of PR D
  ([planners/audit.md](planners/audit.md)): 64 trees per length by stratum, drawn from the plan
  space, and `fcp_audit`. On the train lengths 9.6% of the drawn trees have no plan in format v1,
  and leave the sample as deviation 6 says.
- the outcomes of `docs/prereg.md` §6, ahead of the rest of PR E ([outcomes.md](outcomes.md)): G
  with its held-out best, interval and guard, test-B's confirmation, regret, τ_b, the prediction
  error, the sign tests with Holm and their calibration on the twin, and the breakdowns, in
  `fcp_outcomes`. From 19 Dec also planning time and break-even calls, from E0's table.
- the accuracy check of `docs/prereg.md` §4, ahead of the rest of PR F ([accuracy.md](accuracy.md)):
  a tree is lowered, its blob hashed, loaded and run on the four inputs of §4, and its largest error
  held to 8·u·L, in `fcp_accuracy`. On the train lengths' audit sample every plan that lowers
  passes. Step 2 of the freeze ran it on 26 Dec 2026 to write `accuracy-model-v1.tsv`: on all 238
  test lengths, every planner's plan passes, and every audit plan that lowers.
- Stage B's tools, ahead of the rest of PR C ([stage-b.md](stage-b.md)): `fcp_stageb` times a
  list of whole plans on train lengths, 11 shuffled rounds per length, with `fcp_micro`'s session,
  ledger and refusals; `fcp_fit` turns its `cells.tsv` into B2_f and B1′-fit_f for one seed (§5 of
  the prereg). The tests drive the session on a fake clock and fit made-up times.
- the vDSP wrapper, ahead of the rest of PR D ([vdsp.md](vdsp.md)): Accelerate's DFT and FFT
  entry points as harness instances, placed and filled as plans are. On the train lengths the DFT
  routine takes 10 lengths and the FFT routine the 8 powers of two among them; the two give the same
  bits there, with errors at most 4.7·10⁻¹⁶. `fcp_stageb` times both entry points on the 8 train
  powers of two (`bench/vdsp_rule_plans.tsv`), the run that applies the rule between them
  (vdsp.md §4). It ran on 21 Dec 2026, and the rule takes the DFT routine.
- two of the freeze's checks, ahead of the rest of PR F: `tools/check_builds.sh` builds the named
  targets twice from clean trees in different directories and compares their SHA-256 (`fcp_stageb`
  and `fcp_fit` come out the same and hold no path; `fcp_audit`, which compiles in its source path,
  is caught), and `tools/check_frozen.sh` runs the prereg's `git diff --quiet model-v1` over the
  frozen paths in CI. The accuracy check now covers all 160 train lengths: 9 254 of the 10 240 audit
  plans pass, 986 have no plan, and none fails.
- a node on its own in its context, the first piece of B3m
  ([lowerings/composition.md](lowerings/composition.md) §10): `emit_in_context` writes the plan of a
  subtree as its parent's context places it, with the context's extent as the plan's n, since
  format v1 has no root batch count. Its ops are the shapes B2 costs there, the core loads it, and
  its outputs match the reference; the maps a context's instance uses are B3m's to choose.
- B3m's DP ([planners/b3m.md](planners/b3m.md)): B2's DP with its costs behind an interface, run on
  measured times, with B3m's convolution lengths, `rader()`'s trees timed whole and ties at the
  root to the smaller plan bytes. Under a stand-in timer whose times are B2's predictions, its
  minimum is the least over every plan with its lengths. Each piece the DP asks about has a plan
  (b3m.md §6): the emitter's own ops for it, from IN to OUT through the maps its context had when
  the DP first reached it, with ZEROs where rules I1 and F1 need them. The core loads and runs every
  one at the train lengths 10 to 256. The in-context timer (b3m.md §7) times them on the harness:
  a probe and 3 batches, no spin, flags 1, 3 and 5, with B4's plans whole under entry 4's spins and
  flag 2 as well. From entry 15 (21 Dec) the pieces take flag 2 too: E0's rehearsal at 404213 had
  14% of its pieces timed in batches well under the low clock, which no flag caught. From entry 16
  (21 Dec) a plan timed while other programs' work was over flag 4's h, or left with no batch, is
  timed again after a wait spent spinning until the Mac is quiet. In rehearsal mode a plan that
  holds a test length runs untimed, its B1′ count times D4's constant (θ0's, 0.0370 ns) standing
  in (§8). Both are tested on a fake clock; E0's parts run them (below).
- B4 ([planners/b4.md](planners/b4.md)): every plan timed whole at 5,000 plans or fewer, else every
  top-level choice (a split's order and first radix, a Good-Thomas factor list, a convolution's
  kind and M), each tree's rest B3m's. Its plans come out in time order. Under the stand-in timer
  its best is B3m's where times add.
- the slot runner, the first piece of PR E ([slot.md](slot.md)): `fcp_slot` runs one attempt at
  S1 to S3, E1 to E3 or T1 to T3 from a plan list of trees and blob hashes, in rehearsal mode on
  train lengths. It times every candidate in 31 shuffled rounds, keyed by plan bytes with B2_1's
  twin, and takes the sentinel's reference in the preflight, before the start record. It writes
  the ledger per length below 50 MB a file, the outcomes and gate times tables, and void rules (b)
  and (c). It is tested on a fake clock; its first smoke ran on 17 Dec 2026.
- the list maker, the second piece of PR E ([slot.md](slot.md) §8): `fcp_slotlist` plans every
  train length of a slot with every planner it times (B0, B1, B1′, the fitted B1′-fit and B2 from
  their θ files, B2⁻, the audit sample, vDSP) and writes the slot's list, checked as `fcp_slot`
  checks it. It times nothing. The check against `accuracy-model-v1.tsv` came with eval mode.
- E0's and T0's parts, the third piece of PR E ([slot.md](slot.md) §9): `fcp_slot --slot E0` runs
  one part, one train length. It times every planner's planning there, plans B3m and then B4
  through one in-context timer (B4 sharing B3m's pieces), and checks B4's plans against §4 in
  time order until one passes. It writes the choices as a plan list, the planning times with
  their spins, the checks and the timer's ledger, and stops a part past its time limit, void
  under (d). It is tested on a fake clock; its first smoke ran on 17 Dec 2026.
- the launcher, the fourth piece of PR E ([launch.md](launch.md)): `fcp_launch` numbers attempts
  from the pushed records and runs `fcp_slot` for each. It pushes each start record before the
  timing starts and the attempt's files when it ends, to a rehearsal's own branch. It runs E0's
  and T0's parts in ascending N, repeating a void part up to 3 attempts. It is tested on fakes and
  against a bare repository in a temporary directory. Its first smoke ran on 17 Dec 2026, and the
  rehearsals of 21 Dec were its first pushes to GitHub.
- rule (d)'s watchdog and check, the fifth piece of PR E ([launch.md](launch.md) §3): the
  launcher stops an attempt with no batch ending in a set time (`fcp_slot` sends a heartbeat as
  its ledger lines are written), void under (d), and records each attempt's longest wait for
  `model-v1` to fix that time. An attempt with no end record is judged from the system's crash,
  memory-kill and panic reports, the kernel's memory-kill lines, the boot and shutdown records
  and `install.log`, and the evidence is pushed with it. It is tested on fakes, on shell
  children and on made-up reports.
- two rules for the long sessions, the sixth piece of PR E (deviations 12 and 13,
  [slot.md](slot.md) §4): `fcp_slot` stops timing a candidate once its cell is missing, and times a
  length lost whole to round flags again once the Mac is quiet, as `fcp_stageb` does. By a model
  from Stage B's two ledgers, an E session falls from about 31 hours to about 14. `void.tsv` also
  gives (b) and (c) as the prereg is written. Both are tested on a fake clock. The first ran on the
  Mac in a smoke on 18 Dec 2026, the second in S1's rehearsal on 21 Dec, at four lengths.
- the ledger reader, the seventh piece of PR E ([reader.md](reader.md)): `fcp_read` works an
  attempt out again from its ledger, refuses one whose own files differ, and writes the tables
  `fcp_gate` and `fcp_outcomes` read, under deviations 12 and 13 and as the prereg is written. It
  also gathers E0's and T0's planning times. The thirteenth piece added eval mode. It is tested on
  attempts made on a fake machine, and on files changed by hand.
- build 2, the eighth piece of PR E ([slot.md](slot.md) §10): the preset `release-b2` links
  `fcp_slot`'s object files in the reverse of build 1's order and aligns functions to 64 bytes.
  `tools/compare_builds.py` checks that nothing else differs. Its first slot was S2-2, on 29 Dec
  2026 ([prereg-provenance.md](prereg-provenance.md)).
- eval mode's rules for starting a slot, the ninth piece of PR E ([eval.md](eval.md)): the tags,
  the order of the slots, the restart before S3, E3 and T3, `builds.tsv`, the attempts a slot may
  have, and when its times may be read
- eval mode's view of GitHub, the tenth piece of PR E ([eval.md](eval.md) §4): the tags,
  `builds.tsv`, the attempts on record and when GitHub received them. `fcp_launch --eval --status`
  shows what may start
- eval mode in the launcher, the eleventh piece of PR E ([eval.md](eval.md) §5): it runs a slot with
  every option and file from the tagged commits, and pushes its records to `raw/<slot>`
- eval mode in `fcp_slot`'s driver, the twelfth piece of PR E ([eval.md](eval.md) §6): S, E and T
  slots, started only by the launcher, on the slot's whole set in full.
- the rest of eval mode, the thirteenth piece of PR E: the preflight's check of every plan against
  `accuracy-model-v1.tsv` ([accuracy.md](accuracy.md) §5), E0's and T0's parts, where B3m and B4
  time every plan ([eval.md](eval.md) §6), and `fcp_read --eval`, which writes a set's tables from
  GitHub once its times may be read ([reader.md](reader.md) §5). An E or T slot starts only on a
  list that has E0's or T0's choices ([eval.md](eval.md) §5). Tested on fakes and on a bare
  repository in a temporary directory, before anything ran on a test length.
- the readings of the prereg that were still open, settled on 19 Dec by an adversarial review the
  author asked for ([outcomes.md](outcomes.md) §9): the outcomes' eight, the null control's nine
  conditions, the vDSP rule, the audit draw, the accuracy check's placement, and those of B3m, B4
  and the slot runner. Two depart from the deviation log, and have an entry of their own there (14).
- Stage B in parts ([stage-b.md](stage-b.md) §3, §11): a run that is stopped, or killed, carries on
  another night with the lengths left, and `fcp_fit` reads the parts together. `fcp_stageb` and
  `fcp_slot` now judge the load as they start, before their own check of the plans raises it.
  Run 3 was made this way, in two parts (§12).
- the rehearsals ([rehearsals.md](rehearsals.md)): S1's plan list from the six fits, E1's
  16 lengths, and how long each should take (E0's nine lengths, about 31 hours). Counting what E0
  writes found that a part kept every piece's file to its end, up to 1.2 TB; each file now goes
  after its plan's last batch. All of them ran by 26 Dec 2026, and two limits of `model-v1` are
  agreed from them (§7): 3600 s for the watchdog, 48 hours for a part of E0 or T0.
- the null control's session ([gate.md](gate.md) §6): `fcp_slotlist --null-control` makes its list,
  `fcp_slot` never shares its copies, and `fcp_read --null-control` gives the gate its tables. It
  ran on 21 Dec 2026, and none of the nine conditions passed.
- the model freeze's tools ([freeze.md](freeze.md)): `fcp_slotlist --eval` makes the plan lists of
  the test lengths, and stays locked until step 1 of §2 is on `main`; `fcp_freeze` writes
  `eval-args.tsv` and `builds.tsv`, and checks a commit before it is tagged; `fcp_vdsp_accuracy`
  gives vDSP's error column. The three steps ran on 26 and 27 Dec 2026, and the tag `model-v1` was
  pushed on 27 Dec.
- the thread test, left over from `docs/plan.md` §5 item 10 ([checks.md](checks.md)): one loaded
  plan runs on four threads at once under ThreadSanitizer, and 10,000 calls allocate nothing.
- a dry run of the freeze and the whole evaluation ([eval.md](eval.md) §11), on 23 Dec 2026 and
  again on 26 Dec: every command from step 1 to `freeze-end`, in a scratch clone, on a virtual clock
  and train lengths.
- the two ways out that eval mode still lacked ([eval.md](eval.md) §2 and §5): `--settle`, for an
  attempt whose end the system's records do not explain, and a launcher fixed on `post-freeze`.
  Without the first, one such attempt would have stopped every later slot.
- the report of void and stopped attempts ([reader.md](reader.md) §6), which §3 of the prereg asks
  for: `fcp_read --eval` lists every attempt of a set and gives each its tables on the lengths it
  completed, read up to the point where it was cut off. Tested on a fake machine.
- the figures and tables, ahead of M5 ([figures.md](figures.md)): `tools/plot.py` draws the reports
  of `fcp_gate` and `fcp_outcomes`, as the prereg is written and with the deviations, and refuses a
  report that does not go with its times table. It has run on made-up tables, and on 22 Dec on the
  null control's.
- the three architecture case studies, ahead of M5 ([architecture-notes.md](architecture-notes.md)),
  from Stage A's data and the release build's machine code: the floating-point units alone predict
  the radix-8 loop to 3%, the stride sweep's cliff is the L1's 8 ways, and there is no cliff at a
  page.
- CI's short path (`docs/prereg.md` §2): a push that changes only `results/raw/`, `results/eval/` or
  `docs/prereg-provenance.md` runs only the diff check and the provenance check
  (`tools/ci_scope.sh`), and the branch `post-freeze` skips the diff check, as §5 has it.
- GitHub's record of when a tag is pushed (`.github/workflows/tag.yml`), which §0 of the prereg
  asks for and GitHub does not keep by itself, and the evidence for `prereg-v1`'s
  ([prereg-provenance.md](prereg-provenance.md)). A test tag on 22 Dec showed that it works.
- the session that times what `-fbounds-safety` costs
  ([architecture-notes.md](architecture-notes.md) §4), left from M3. It ran on 27 Dec 2026.
- step 1 of the model freeze ([freeze.md](freeze.md) §2), on 26 Dec 2026: the six fits, every slot's
  options and the audit sample. From its merge on, the fitted planners may run on the test lengths.
- two tools for the evaluation's days, in `eval/`, outside what `model-v1` froze:
  `eval/provenance.py` writes the attempts' rows of
  [prereg-provenance.md](prereg-provenance.md) from GitHub, two pushes for each of 238 parts and
  nine sessions, and `eval/reports.py` makes every report of a set at once
  ([figures.md](figures.md) §1). The first made the rehearsals' 12 rows again as they had been
  written by hand.
- the README's results, before there are any: `eval/readme.py` writes them from the reports, and its
  sentences for every verdict, of either sign, were pushed before the first slot started
  ([figures.md](figures.md) §1).
- one command that opens a set ([eval.md](eval.md) §10): `eval/open_set.py` runs the reader, the
  reports, the figures and the README's results in order, or the list of the next three slots.
- the outcomes worked out a second time ([outcomes.md](outcomes.md) §10): `eval/recheck.py`, written
  from the pre-registration before its author had read the frozen code, agrees with it on every
  number. `eval/open_set.py` holds each report to it as a set is opened.
