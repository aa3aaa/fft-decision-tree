# Deviations from the pre-registration

Each entry is its own commit, appended below. `docs/prereg.md` §0 says what an entry contains
and how a deviation is reported.

## 1. Per-length ctest durations of 54 test lengths

**What changed.** §2 says that accuracy tests over test lengths run as one test case, so no
per-length duration exists, and that outside eval mode `ctest` durations never time a test length.
The M1 exit test (`tests/accuracy_test.cpp`, first pushed to `main` at 2026-11-26T17:28:52Z by the
activity log) broke both rules: it gave every 7-smooth N ≤ 4096 its own GoogleTest and ctest case,
including the 54 test lengths in that set (36 testA, 18 testB). So ctest and GoogleTest recorded a
wall time for each of those 54 lengths. The times are in the logs of every CI run from Actions run
45868084040 until the fix, which stay on GitHub until Actions deletes them, and they were in local
build trees (`Testing/Temporary/CTestCostData.txt` and `LastTest.log`). Each one is the time of a
whole case: about 40 plans of that length, each on the four accuracy inputs, plus the O(n²)
double-double reference, which dominates. None is the run time of one plan. Some of these lines
were shown in terminal and CI output during development. None was collected, analysed or used
to plan, fit or choose anything.

**Why.** The test was written one case per N, to keep each case within ctest's timeout, without
checking it against §2. The provenance file then described these case times as not timing a
length, which §2 contradicts. That reading is withdrawn.

**The fix.** From commit `0c2c6d8`, this entry's parent, the 54 test lengths run in one case,
`Exit.TestLengthsWithinTheErrorBound`. A test pins that no test length has a case of its own,
and the test binary aborts if it cannot read the length table. On 2026-11-27 the local copies
were deleted: the build trees' ctest data, the per-commit build logs of the history regroup, and a
review agent's test log. Copies quoted inside the coding assistant's own session records on the
author's machine are left to the author to delete. The CI logs are left as they are, as part of
the record.

**Results it can affect.** None has been computed yet: no planner is fitted (M4), and no test
length has been timed by the harness. A reader of these case times could in principle form a
prior about the relative cost of test lengths before the fit, which could bias choices made in
M4. Every outcome is reported as written, as §0 requires.

## 2. The source of a tag's push time

**What changed.** §0 says that after each push of a tag, its commit SHA and GitHub's push time
from the repository's activity log are added to `docs/prereg-provenance.md`. The activity log
(`GET /repos/{owner}/{repo}/activity`) records pushes to branches only, never tags, so it cannot
give a tag's push time. `docs/prereg-provenance.md` therefore takes a tag's time from the
repository events feed (its `CreateEvent`) when that feed shows one. Beside it, it gives the
activity log's time for the push of the tagged commit to `main`. As of 2026-11-27 the events
feed shows no `CreateEvent` for `v0.0`, `prereg-v1` or `pre-regroup`, so those rows stay pending.

**Why.** The activity log has no record to copy. For `prereg-v1` the evidence that the lengths
and this document came first does not rest on the tag: the tagged commit `533669e`, which holds
them, was pushed to `main` at 2026-11-26T17:18:44Z by the activity log, and CI run 45866652603
started on it two seconds later. The tag only names that commit.

**Results it can affect.** None. It changes where one timestamp is looked up, not what is frozen
or when.

## 3. The project's name in `docs/plan.md`

**What changed.** `prereg-v1` freezes `docs/plan.md`. Commit `4deea4f` ("docs: rename the project
to fft-decision-tree", first pushed to `main` at 2026-11-26T21:08:30Z by the activity log)
changed four of its lines: the title and three mentions of the repository and local directory
now carry the new name `fft-decision-tree`, and two of them say the old name and the date of the
rename. Nothing else in `docs/plan.md`, and nothing in this document or in
`results/prereg/lengths.tsv`, has changed since the tag (`git diff prereg-v1 -- docs/plan.md`).

**Why.** The project was renamed. The edit was made without an entry; this entry records it.

**Results it can affect.** None. No method, length, rule or threshold changed. Later changes to
the plan's schedule, such as the hours re-estimate after M1, go in other files, not in
`docs/plan.md`.

## 4. A spin before every timed batch, with the reference taken the same way

**What changed.** §3 (Unit) says that each timed batch follows one untimed call of the same
candidate, and §3 (Memory) lists a batch's steps: the candidate is loaded, its buffers are
allocated, its untimed call and timed batch run, and everything is freed. `docs/plan.md` §4, whose
measurement protocol stays in force as made exact in §3, says the untimed call runs "right before"
its timed batch. From commit `9e59854`, this entry's parent, the harness spins the bench
thread for 100 ms between the untimed call and the timed batch of every batch it times as data.
The spin is the busy loop `bench::warm_up`, never a sleep. It comes before:
- the opening sentinel batch of every round try;
- every candidate's batch;
- every batch re-run, after that re-run's fresh untimed call;
- each of the preflight's 31 sentinel batches;
- each of the 3 batches of the harness's in-context timer, through which B3m and B4 time every
  candidate (§6).

Each probe that sets m (not data) has one 100 ms spin after its untimed call, before its first
doubling; its doublings then run back to back.

The preflight's medians are the references of flags 2 and 6, so the references are now taken in
the same clock state as the batches they judge. A batch's steps become: load, allocate, untimed
call, 100 ms spin, timed batch, free. Flags 1, 2, 3 and 5 are still decided over the timed batch
alone. Flag 4's window now contains the spins, which count as the bench thread's own CPU time.

B3m and B4 therefore measure their candidates in the state that T is measured in. Their planning
time includes at least 0.4 s of spins per timed candidate: one before each of its 3 batches and one
in its probe. Planning time and break-even calls (§6) are reported twice, from the same E0 (T0)
data: as measured, and as measured less 0.1 s for every spin, counted from the ledger (4 per timed
candidate, plus one per batch re-run). Neither is the planning time as written, which no run
measures.

The preflight also fails, and nothing is timed, if its reference frequency is more than 1% from
4.415 GHz, the top P-core level measured in train sessions.

This entry also records two rules that §3's text lacks:
- A round whose opening sentinel batch is still flagged (flag 1, 2, 3 or 5) after its 3 re-runs
  carries flag 6, and is re-run like any round with flag 6. The harness has done this since commit
  `4d99c20`.
- In void rule (b), a batch is a logical batch: one per round try and candidate, the sentinel
  included, in every round try, whether it was kept or re-run. It is still flagged after its re-runs
  when its last try carries flag 1, 2, 3 or 5. Flags 4 and 6 belong to rounds and never flag a
  batch. The preflight's batches and the probes are not counted. The `model-v1` code keeps this
  definition.

The following are unchanged:
- the 1 s spin before a round re-run (§3, Re-runs);
- the 1 s spin that opens each length, so that flag 4's window has a sample at least 1 s old;
- the 0.3 s spin before the preflight's sentinel batches;
- 31 rounds, 3 re-runs, and the values c and h.

Not a deviation: in commit `3e7a21b`, under §3's rule that the harness at `model-v1` "may replace
2% and 3%, using train sessions only", flag 6's 3% becomes 6%. Flag 2 stays at 2%. These values
need no entry; they are listed here so that the whole change is recorded in one place. Both were
chosen after A/A runs 3 to 5 (`results/dev/m1-aa-3` to `-5`) and the diagnostic session
`results/dev/clock-diag-1` had been seen, and 6% was chosen so that coverage would pass on that
session's data. A coverage pass under it is therefore weak evidence for it. Both are train-only.
A/A runs 3 to 5 stay FAIL, and none is re-scored under the new rule.

**Why.** The P-core clock of this Apple M4 has two levels, 4.415 and 4.043 GHz (ratio 0.9157). It
drops to the low one a few ms into FFT work after a spin. In A/A runs 3 to 5, flag 2 marked 22% to
36% of first tries, and coverage failed in all three: 6, 0 and 9 of 69 lengths were present.

The diagnostic session `results/dev/clock-diag-1` timed the A/A procedure with no pause and under
five pauses. It used `fcp_clockdiag` from PR #12, its results are in PR #13, it timed train lengths
only, and it was not scored.
- With a 100 ms spin between the untimed call and the timed batch, 1 of 891 first-try batches
  carried flag 2, against 264 of 978 with no pause. No band-3 first try of the plan or the twin was
  more than 2% off the reference frequency (0 of 142).
- A 100 ms spin placed before the build instead left the timed call at n = 663552 partly at the
  low clock: its median frequency was 0.975 of the reference, and 45 of 140 band-3 first tries
  were more than 2% off.
- A 10 ms spin did not hold the clock over consecutive rounds. At n = 663552, from round 2 on, 14
  of 58 first tries were within 2% with the spin after the untimed call, and 1 of 50 with it before
  the build.
- Sleeps never restored the clock for the sentinel workload from the low state: 0 of 8 at every
  sleep length.
- The diagnostic's own pick rule, fixed before the session (workload 1024, pre-low trials), chose
  1000 ms: the 500 ms cell had 29 of 30 trials within 2%, and its lower bound, 0.7993, fell just
  under the 0.80 floor. 100 ms was chosen after seeing the session's full-procedure part, where
  1000 ms raised cycles per call by 31% at n = 54880 and flag 6 tripped on 0.354 of round
  sentinels. 1000 ms would also add 6417 s of spins to an A/A.
- The session did not diagnose the probe's spin: its probes followed one 0.3 s spin placed before
  the build. Nor did it diagnose the in-context timer of B3m and B4, which does not exist yet.

A reference taken as before, from back-to-back batches with no spin, did not hold its state:
between the session's opening and closing measurements its frequency fell to 0.9758 of its first
value. The references taken with the spin held 0.9998 to 1.0000. So the reference batches take the
same spin as the batches they judge. That puts the reference in the same clock state, but its
sentinel time still read about 1% slow: 1.20% against the median of the same procedure's clean
round sentinels.

The spin sits after the untimed call, so that the timed batch starts at the high clock. For the
larger lengths it partly undoes the untimed call's warm-up. At equal clock, cycles per call were
2.1%, 2.5% and 1.2% higher than with the spin before the build at n = 16384, 54880 and 1048576.
Each timed batch still follows one untimed call, but no longer right after it, as plan §4 says.

Flag 6 at 3% failed for a reason that no pause fixes. The opening sentinel's time varies with each
freshly built instance: its cycles per call have an SD of about 1.9% between instances and 0.8%
within one, while the clock stays the same. At 3%, under the 100 ms spin, the session lost 2 of 239
rounds, one of them partly on flag 4. For a 90% chance of passing, the A/A's coverage rule allows
about 1 lost round in 528. Hence the new value. At 6%, flag 6 is a guard against gross outliers
only. Plan §4's purpose for it, that "a sentinel kernel drifts by no more than 3%", is no longer
met: a fixed kernel's cycles per call can drift by up to 6% at the top clock without being
caught. A sentinel batch at the low clock is caught by flag 2 and, if it stays flagged, by the rule
recorded above, at any flag-6 value. Keeping one sentinel instance for a whole attempt is the
untested way to restore a tight drift guard.

The text never said what happens when the sentinel's batch flags persist. Such a sentinel has no
clean time to judge, so the round is re-run. Nor did it say what counts as a batch in void rule
(b).

**The fix.** The harness change, its tests, and `fcp_aa` printing every value in force before its
first batch are in commits `a7a3f6a` to `9e59854`. Under §0 this entry departs from plan §4's
"right before", which the opening notes of `docs/prereg.md` keep in force, and `docs/plan.md` stays
as frozen. `fcp_aa`'s ledger also records, for each batch, the measured length of its spin and the
base address and offset slot of each of its buffers. The fresh A/A runs on a build of a commit
that contains both this entry and the code, after both are pushed. Earlier A/A runs are not
re-scored.

What follows a failed fresh A/A is fixed here, before it runs. A failed run stays FAIL and is
never re-scored under a later rule; a replay may be cited only as a diagnostic. A failure on
precision or bias alone does not reopen the spin, its placement or the flag values. For the M1
exit, at most one further change and fresh A/A follow, each fixed before its run and recorded the
same way: an entry for a change of procedure, and for a change of value a note like the one above
on flag 6. If that run also fails, the M1 exit's A/A criterion is reported as not met, with
every A/A run listed.

**Results it can affect.** Every timing collected after this push: the A/A and, after `model-v1`,
every S, E and T attempt, E0's and T0's planning included.
- T becomes the time per call of a batch that starts after a 100 ms spin, which itself follows
  one untimed call. For the larger lengths that is up to a few % slower than without the spin.
- The lost warm-up may differ between candidates with different memory footprints. So the log
  ratios between candidates, and the gate, G, regret and τ_b built on them, may differ from what
  the procedure as written would give.
- The spread of T at the larger lengths was wider under this placement in `clock-diag-1` (ln T IQR
  at n = 54880: 0.051, against 0.011 with the spin before the build). So the A/A floor M_s is
  likely larger, which makes the gate harder to pass. M_s, and every rule calibrated on A/A pairs,
  are measured under this procedure.
- B3m's and B4's choices are measured under this procedure, and through them best_N, G, regret
  and the per-length tables that include B3m.
- Planning time and break-even calls: the spins add to B3m's and B4's planning time, which favours
  B2. They are reported both ways, as above.
- The time limit of one E0 or T0 part, which E0's rehearsal sets, includes the spins.
- Flag 6 at 6% re-runs fewer rounds, which changes which batches enter T. That is an effect of the
  new value.

None of these has been computed: no slot has run, no test length has been timed, and B3m and B4 do
not exist yet. A/A runs 3 to 5 and `clock-diag-1` were collected before this push. Every §5 and §6
outcome is computed by the `model-v1` analysis on data collected under this procedure. An outcome
under the as-written collection protocol, an untimed call right before the timed batch, cannot be
computed, and the report says so next to each outcome.
