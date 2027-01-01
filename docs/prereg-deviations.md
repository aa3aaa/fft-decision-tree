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

## 5. An idle battery at the preflight, and the battery logged before each length

**What changed.** `docs/plan.md` §4's preflight requires AC power with `ioreg` InstantAmperage ≥ 0,
and §3 runs that preflight before every attempt. From commit `c050bf4`, this entry's parent, the
preflight requires an idle battery instead:
- the providing power source is AC Power, and ExternalConnected is 1;
- InstantAmperage is from 0 to +100 mA, inclusive;
- the battery is full or holding: FullyCharged is 1, or IsCharging is 0.

This is the gate of `docs/clock-diag-2.md`'s idle passes, fixed before any of its passes ran. A
Mac with no battery fails the check, as does a sample with InstantAmperage or ExternalConnected
unreadable, or with FullyCharged and IsCharging both unreadable. One of those two is enough, as in
the page's gate. A charging or draining battery fails it, and the wait loop waits. The adapter's
watts are read and recorded, but not checked.

The check is one function on a battery sample, with its own tests. It replaces
`battery_not_draining` in the shared preflight (`bench/sysprobe.cpp`), so it applies to the A/A
and to every later timing session: every S, E and T attempt and every E0 and T0 part.
- An attempt whose preflight never passes does not start, and the failure is logged, as §3
  already says.
- In a launcher run of E0 or T0 parts, a part whose battery check fails ends the run. The next
  part starts a new launcher run, which checks the load average.
- `fcp_clockdiag` and `fcp_clockdiag2` call the same preflight, so builds of them from this
  commit cannot run a full charging pass. A smoke pass needs only the bench lock and no fuzz
  processes from the preflight, so it is not affected. The pinned build that ran clock-diag-2 is
  unchanged. Any later charging diagnostic needs its own entry. For a rebuilt `fcp_clockdiag2`:
  - a full idle pass that misses the gate, or whose battery cannot be read, stops at the
    preflight with exit 6, not 4 or 7;
  - exit 4 stays possible when the battery changes between the preflight's read and the pass's
    own gate read, and exit 7 likewise if the pass's own gate read cannot be read;
  - its own gate keys in `config.tsv` become `diag_battery_gate` and `diag_battery_during`, as
    `fcp_aa`'s values in force now hold `battery_gate` and `battery_during`.

**The reads.** Every session reads the battery and the adapter before each length and once at the
end. The reader moves from `bench/clockdiag_sys.cpp` into the bench library, and
`fcp_clockdiag2` uses it unchanged.
- In `fcp_aa` the reads sit in the length loop, before the length's probe and outside
  `run_length`, as in `fcp_clockdiag2`. They go to `power.tsv` beside the ledger, in
  `fcp_clockdiag2`'s columns. In clock-diag-2 a read before a length took 0.21 to 0.51 ms.
- `power.tsv`'s first row is the preflight's own read (kind `gate`). Its time, thermal level and
  read time are NA, since the read falls inside the preflight. It is left out of the share below
  and is the base for the first change of watts.
- A failed write to `power.tsv` is reported on stderr and never changes the result.
- The S, E and T runners do not exist yet. Each must make the same reads into its attempt's
  `power.tsv`. A test of each runner, written before `model-v1`, checks that it writes one row
  before every length and one at the end.
- `power.tsv` is part of an attempt's ledger under `results/raw/<slot>-<attempt>/`, and it is
  pushed with it within 24 hours. Its per-length times are times from the attempt, so §3's blind
  rule covers them. While an attempt runs, the harness shows no battery read.
- The adapter's watts come from `IOPSCopyExternalPowerAdapterDetails`, as in clock-diag-2. After
  its first call it leaves one parked thread in the process. `fcp_aa` first calls it in its
  preflight, before the sentinel batches. So from m1-aa-7 on, the process has two threads, as
  every clock-diag-2 pass did (threads 2 in every read) and A/A runs 1 to 6 did not. Flags 1 and
  3 read process-wide counters, so a wake of that thread inside a batch would flag it. In the
  idle passes, 0.14% and 0.17% of batches carried flag 3, against 0.21% and 0.31% in m1-aa-5 and
  m1-aa-6. The note in `bench/sysprobe.hpp` that the harness is single-threaded is corrected.

**If the battery leaves the condition during a session**, the session goes on and is scored
as written. A read leaves the condition when:
- InstantAmperage is outside −100 to +100 mA, the page's in-pass band;
- ExternalConnected is not 1;
- InstantAmperage or ExternalConnected could not be read.

After its last length, the session's own output lists every such read with the length it came
before; the final read comes after the last length. The output also lists every change of the
adapter's watts. It gives the share of distinct battery updates in condition, counted as the page
counts them: the reads before each length and the final read, one per UpdateTime, the first read
of each deciding. No threshold applies to the share. For E and T slots, the `model-v1` analysis
code produces the same list from `power.tsv`.

No A/A run or slot attempt is voided, re-scored or repeated because the battery left the
condition (for E0 and T0, no part). For slot attempts this matches §3, under which no other reason
voids an attempt. Void rule (d) is unchanged: an attempt stopped by a battery or power shutdown is
void under it.

**The values in force** gain `battery_gate` (the check above) and `battery_during` (the band, and
which reads count), and `deviation` becomes 5. `fcp_aa` and the harness print them with every
other value in force before the first batch, so every start record carries them. The
`Aa.ValuesInForce` test changes with them. Nothing else in the procedure changes: entry 4's spin,
the flags and their values, and the rounds all stay. No time-of-day rule is added.

**m1-aa-7** is the one further fresh A/A that entry 4 allows after m1-aa-6. It is the first launch
of `fcp_aa` that passes its own preflight, that is, the first that reaches its first length: its
`power.tsv` holds a read before a length.
- A launch can stop before its first length at any of these, all part of its preflight:
  - the system checks and QoS;
  - creating its files and writing `config.tsv`;
  - the sentinel batches;
  - entry 4's reference guard, which entry 4 counts as part of the preflight.
- Such a launch is logged, its files are kept in a directory of their own, and it is not the
  fresh A/A. The launcher waits and launches again, for up to 8 hours.
- The launcher launches again only when the launch's output shows one of `fcp_aa`'s own stops
  from before the first length and no failed write to `power.tsv`. Otherwise it launches no
  more. Whether that launch reached its first length is then read from its output, and no other
  launch is made until that is settled.
- As entry 4 fixes, if m1-aa-7 fails, the M1 exit's A/A criterion is reported as not met, with
  every A/A run listed.

Its run steps ask for Optimized Battery Charging off, the charge limit at 100%, and the 35 W
adapter with nothing in its other port. These are run steps, not part of the rule. They are not
checked, and a session run otherwise is neither a departure nor void.

**Why.** m1-aa-6 (`results/dev/m1-aa-6`) failed coverage: 10 of its 17 top-band lengths were lost
to flag 2, their long high-IPC calls running 2% to 7% below the 4.415 GHz reference.
- It ran from 19:16 to 19:32 local time.
- Its preflight passed with the battery charging at +2495 mA.
- Its adapter is not recorded. On 35 W in clock-diag-2, about 2500 mA carried 30 to 32 W into
  the battery, more than 17 W could give, which fits the 35 W adapter.
- Its wait log had read −207 mA under an hour earlier.

Clock diagnostic 2 (`docs/clock-diag-2.md`, PR #17, results in PR #19) was fixed and pushed before
any of its passes ran. It ran `fcp_aa`'s procedure on the 69 train lengths, unscored, on the
night of 2026-11-30 to 12-01.
- **No charging pass.**
  - At launch the battery was at 42%, not the 10 to 20% the run steps asked for. It charged at
    about +2500 mA on 35 W while the 15-minute load stayed above 2.
  - Between 14:13Z and 14:15Z (01:13 and 01:15 local) the adapter's reported power fell from
    35 W to 17 W. By 14:17Z the current had fallen to about +1210 mA, below the charging gate.
  - At 14:31Z the battery reached 80%.
  - No read that night met the quiet, the gate and the load together, so the condition m1-aa-6
    failed under was never measured.
- **Two idle passes, both valid.** They ran at 03:15 and 04:28 local time, with the battery full
  at 0 mA in every update, on 17 W.
  - Neither lost a top-band length to flag 2 (L2 0).
  - First tries with flag 2 were 2 of 4200 and 4 of 4260, none in the top band.
  - Ten of the 11 high-power lengths had a median f/f_ref from 1.0001 to 1.0005. 714420 had
    0.9932 and 0.9936.
  - The passes differed by ≥ 0.005 on none of the 11.
- **The reading of record** is `battery_rule_unconfirmed`. The page's table makes the change the
  battery rule, "since it fixes the condition that held", and reports the cause as not shown.
- **The adapter.** The page put every pass on the 35 W adapter, but its launcher checked the
  adapter only at launch, so both idle passes ran on 17 W. The 35 W idle evidence is
  `results/dev/clock-diag-1`, on 35 W with the battery at 0 mA and not charging in all 280
  samples, at 02:58 to 03:27 local time.
  - Under its condition that matches entry 4's spin (`p100_timed`), 663552 held within 2% on all
    74 first tries, and 1048576 on all 68, in 3 clusters each.
  - So the idle condition held on both adapters, and the gate does not check the watts.
  - While charging, the Mac drew nearly all of either adapter's rating: 34.7 W on 35 W, about
    30 W of it into the battery, and 17.55 W on 17 W, about 15.6 W of it into the battery.
  - Idle, it drew at most 8.6 W in clock-diag-2's passes and 9.9 W in clock-diag-1.
  - With the current inside the band, the adapter covers the Mac's draw, whatever its rating.

So the evidence is that, with the battery idle, no top-band length was lost to flag 2 and the
high-power lengths kept the reference clock. On 35 W this was shown for 663552, and for 1048576,
the other top-band length clock-diag-1 timed. On 17 W it was shown for all 11.

It does not show that charging caused m1-aa-6's loss. Time of day is not separated from it: every
session in which the top band held ran between 02:58 and 04:41 local time, and m1-aa-6 ran from
19:16, while charging. No time rule is added, for three reasons:
- the reading's change does not include one;
- entry 4 allows one change;
- a rule that separated them would be chosen from these data.

m1-aa-7 records its start time.

The rest of the entry is needed because `fcp_aa` records the battery only once, as InstantAmperage
in its preflight output, and never the adapter. The page also leaves to this entry what happens
when the battery leaves the idle state mid-run.

**Known differences and untested states.**
- **The tool that held differs from `fcp_aa`.** The passes ran `fcp_clockdiag2`, which writes no
  file inside a round.
  - For each ledger row, `fcp_clockdiag2` reads the clock once and keeps the row in memory. It
    also keeps the per-CPU ticks at each CPU sample.
  - `fcp_aa` formats each row into a stdio buffer between batches. That buffer reaches the file as
    a write of about 4 KB inside rounds, about every 17 rows, and m1-aa-7 keeps that.
  - The seeds also differ.
- **Holding below full is untested.** The gate admits a battery holding below full (IsCharging 0).
  - Every idle read in clock-diag-2 was at 100% with FullyCharged.
  - clock-diag-1 recorded no charge level. Its battery read 12.55 V at 0 mA, 0.65 V below
    clock-diag-2's full battery (13.20 to 13.22 V), so it may have been holding below full.
  - Holding below full has never been observed with the charge level recorded.
- **How often the battery leaves the condition is not known.** On the diagnostic's night the
  adapter's reported power fell from 35 W to 17 W, for a reason not recorded. On m1-aa-6's evening
  the battery went from −207 mA to +2495 mA within the hour.
- **Flag 4 is not changed.** Both idle passes lost lengths to it: 3 and 2, each one round of four
  flag-4 tries.
  - The load was on the E cluster, and most of it came 10 to 12 minutes into the pass.
  - Two of idle-1's three were top-band lengths, 67228 and 113400.
  - m1-aa-7 can lose lengths the same way.
- **714420 is the closest to flag 2's limit.**
  - Its medians were 0.9932 and 0.9936 of the reference, and its 10th percentiles 0.987 and 0.990.
  - Its lowest first tries were 0.984 and 0.982. That is inside flag 2's 2%.
  - Its median and 10th percentile leave less room than those of the other ten high-power lengths.
    Single first tries of 204120 (0.981 in idle-1) and 518616 (0.984 in idle-2) came as low.

**The fix.** These are in commits `782efb7` to `c050bf4`:
- the check and its tests;
- the reader's move;
- the reads and `power.tsv`;
- the end-of-run list;
- the values in force;
- `fcp_clockdiag2`'s own keys.

m1-aa-7 runs on a build of a commit that contains both this entry and the code, after both are
pushed. Earlier A/A runs are not re-scored. Nobody computes a, T or an A/A statistic from
clock-diag-2's ledgers, and they are never pooled with, or substituted for, the lengths of any
A/A run. `docs/plan.md` stays as frozen.

**Results it can affect.**
- **Every timing session after this push.** None starts while the battery charges or drains.
  A session can wait hours after the Mac is plugged in. On the night, the battery took 2 h 36 min
  to go from 42% to idle, 1 h 54 min of it on 17 W. The wait on 35 W alone was not measured.
- **M_s and the §6 calibration.** Both come from the slots' own twins: §5 takes each gate
  session's mean |a|, and §6 uses the twin pairs of E1 to E3. So they are measured with
  the battery idle, like every T.
- **Timing between lengths.** The reads add under 1 ms per length, and none falls inside a round,
  so no batch, planning time or break-even count includes one. The parked thread is above.

This entry changes no analysis. As §0 requires, every §5 and §6 outcome is reported first as
written: the `model-v1` code's output on the slot data as measured. An attempt that passes this
preflight also meets plan §4's preflight as written (AC power, InstantAmperage ≥ 0), so none is
left out of the as-written analysis. What no run measures is a slot under plan §4's preflight
alone, for example one started while the battery charges, and the report says so next to each
outcome.

None of these has been computed yet. No slot has run, and no test length has been timed. A/A runs
1 to 6 and both clock diagnostics were collected before this push.

## 6. Candidate trees that have no plan in format v1

**What changed.** `docs/plan.md` §3 lists the candidates of a node, with Cooley-Tukey "over every
ordered split" and Good-Thomas "over every coprime split", and assumes that each has a plan. From
commit `37462d7` (M2 PR P7) the plan of a tree is what `lower()` writes in plan format v1, and not every
tree has one.
- **No split is left out by its shape.** Items 1 to 8 of the list lower at the root and below any
  other node, in both directions and placements (the in-place adapter at the root is for in-place
  plans only). Each pass of a Cooley-Tukey split, DIT or DIF, and each factor of a Good-Thomas split,
  can be any tree, and so can each of the two inner transforms of Rader and Bluestein.
- **Trees over a cap have no plan.** The format allows 4096 ops, 64 tables, 2^28 work elements, 2^34
  element-steps and 2^31 bytes per plan (`docs/format.md` §5). The caps hold for the whole tree,
  so each part of a refused tree can be fine on its own.
- **Two layouts of Good-Thomas stay where they were.** `good_thomas` can write two leaf factors
  without scratch, as `direct` or `rotated`. §3 does not list them: they are other plans for the same
  split. They lower only as the plan that `good_thomas` writes: at the root, with the leaf it picks for
  each factor, and `direct` only out of place. Elsewhere the split lowers in its third layout,
  `scratch`.

`lowerable(tree, placement)` says which well-formed trees have a plan, from the tree alone, and
`lower()` throws `unlowerable` for exactly the others. `docs/lowerings/composition.md` §7 has the rules.

**Why.** The caps bound the loader's work on a plan it does not trust, and they were in format v1
before the composer. Raising them for trees that no planner is expected to choose would weaken the
loader's bound for nothing. In general the two layouts need a transform with rotated outputs, or a
scatter in two steps, which only a leaf has. Format v1 could hold a few of the trees refused for them,
such as `good_thomas`'s own plan under an adapter, but the same split has a plan as `scratch`.

**How much it leaves out.**
- For every N from 2 to 4096, one tree of each family that N has (Cooley-Tukey for composite N,
  Good-Thomas by prime powers, Rader in both forms for odd primes, Bluestein) is within the caps in
  both placements. `Compose.EveryNTo4096IsLowerableInEveryFamily` checks it.
- B1′'s tree is within the caps at all 406 lengths of `lengths.tsv`, in both placements.
  `B1prime.EveryPreregLengthIsLowerable` checks it.
- Trees of §3's grammar over a cap do exist, mostly over the 64 tables. How often a planner with a
  fitted cost chooses one, or the audit sample draws one, is not known yet.

**The fix.** These rules apply from `model-v1`, to every planner it freezes.
- **B1, B1′, B1′-fit, B2 and B2⁻** search §3's candidates as if all had a plan, and ask `lowerable`
  about the tree they chose, in the placement it will run in. If it is refused, the planner has no plan
  at that N. It does not look for a second best. `docs/prereg.md` §6 already says this of a B3m choice
  that fails §4.
- **B0** is the report's tree. If it has no plan, B0 has no plan at that N.
- **An N without a plan** is treated as §4 treats an N whose plan fails the error check, with another
  reason. It leaves every comparison that involves the planner. For the gate, it leaves all 9
  conditions if the planner is one of B1′-fit_1..3 or B2_1..3. It is recorded in the same committed
  file, with the cap and the tree, as a tree without a plan and not as a correctness failure.
- **B3m and B4** time plans, so they leave out a candidate whose tree, in its context, has no plan. The
  number left out at each N is reported.
- **The counting DP and the audit sample** count and rank the trees of the grammar without asking
  `lowerable`, so that counts stay sums over states. A drawn tree without a plan is treated as §6
  treats a plan that the loader rejects: it leaves the sample and is reported. If N has at most 64
  trees, all are taken, less those without a plan.

**Results it can affect.** Only at an N where a tree without a plan is chosen, timed or drawn:
- **The gate.** 𝒩 loses an N where B1′-fit_f or B2_f has no plan, for any f, and with it r, D_{f,s}
  and M_s there.
- **G, its guard and its interval.** 𝒩_G loses an N where B1′-fit_1 or B2_1 has no plan (for the fits 2
  and 3, their own 𝒩_G). best_N^(−s) is the best of the plans that exist: a candidate planner may have
  none, B3m and B4 search fewer, and the audit sample may be smaller.
- **Regret**, through best_N^(−s), and for planner P at every N where P has no plan.
- **Kendall τ_b, its session-to-session reference, and the prediction error**, through the audit plans:
  an N can have fewer than 64, and its strata can lose plans unevenly. The prediction error also loses
  B2_1's own plan where there is none.
- **The per-length tables, the calibration, and the planning times and break-even calls**, where one of
  the planners compared has no plan at N. A smaller family also changes Holm's adjustment for the rest.
- **Test-B** in the same ways.

A plan that does not exist cannot be timed, so best_N^(−s) is the best of v1's plans, not of §3's trees.
B1′ is not affected at any pre-registered length (above). For the other planners it is not known yet,
since they do not exist. The report lists every case.

This was decided before `model-v1`, and before any plan was timed at a test length (entry 1's `ctest`
durations are of whole test cases). No plan of a test length was executed for it. The only work on
test lengths was counting, and planning and loading every N ≤ 4096 in aggregate test cases.

## 7. Property tests that ran, and timed, single test lengths

**What changed.** §2 allows property tests of the plans of test lengths as untimed work. It also says that
accuracy tests over test lengths run as one test case, and that outside eval mode nothing times a test
length, `ctest` durations included. From its first commit, `b5ff351`, until `08dbfc2` (PR #28, merged at
2026-12-02T21:51:08Z), `tests/property_test.cpp` kept to neither:
- **Accuracy outside the one case.** `Property.HardErrorBound` ran plans of 60 drawn 7-smooth N up to
  2048, 13 of them test lengths. `Property.EveryPlanUpToSixtyFourWithinTheBound` ran every M1 plan of
  every 7-smooth N from 2 to 64, 13 of them test lengths.
- **Runs that could be narrowed to one length.** Nine properties drew from all 248 7-smooth N up to 4096
  (the one above up to 2048), 54 of them test lengths. Eight ran the plans they drew: with the default
  seed and counts, 268 of 1230 cases were a test length, 52 different ones. The ninth,
  `Property.SerializeParseSerialize`, only built and loaded them. A normal run is one case over many
  lengths. But `FCP_PROP_CASE` ran them on one length, `FCP_PROP_CASES=1` on one draw, and a check that
  throws ended a test at that draw.

**What was timed.** On 2026-11-26 (UTC), three agents of one code review by the coding assistant made such
runs:
- Two replayed N = 8 (testB) with `FCP_PROP_CASE`. The first printed no times. The second printed
  GoogleTest's time of each test, in whole milliseconds.
- The third ran a copy of the tests with a planted exception and printed the same times. It ended one test
  after N = 320 (testB) alone, and `SerializeParseSerialize` after N = 75 (testA) alone.

Each is the time of one whole check, with building and loading the plan, the inputs and the comparison.
None is the run time of one plan.

This comes from the assistant's session records on the author's machine, searched with the times masked.
Some records of that day no longer exist, so other such runs cannot be ruled out.

**Why.** Entry 1 moved M1's exit test into one case and did not look at the property tests.

**The fix.** From `08dbfc2` the property tests draw no test length, whatever the seed and count, and
`FCP_PROP_CASE` refuses one. `Property.NoCaseIsATestLength` checks both. `8565a14` then removed the test of
every plan up to 64: the exit sweep runs those plans, with the test lengths in its one case,
`ExitM2.TestLengthsWithinTheErrorBound`.

**Results it can affect.** None is known. No record that still exists shows that any of these times was
collected, analysed or used to plan, fit or choose anything, and no planner is fitted yet (M4). As in
entry 1, a reader of them could in principle form a prior about a test length before the fit.

## 8. B0 was pinned after durations of test lengths existed

**What changed.** §2 says that B0 is pinned in M2, before any test length is timed. The pin, a unit test of
B0's whole tree at the 20 train lengths named there, was committed on 2026-12-03 (`36db21a`). By then two
kinds of time at test lengths existed, both from tests and not from the harness:
- entry 1: the test durations of the 54 test lengths in M1's exit test;
- entry 7: the test durations of runs of property tests that came down to one test length.

No harness had timed a test length, and no plan of B0 had been built or run, at any length.

**Why.** Both kinds come from tests of M1 and were made on 2026-11-26 and 2026-11-27 (UTC), before work on M2
began. Entry 1's were recognised as times of test lengths on 2026-11-27, entry 7's only on 2026-12-03. By
then B0 could no longer be pinned before them.

**How the pin was made.** B0's rules are those of the group report, which was finished before this repository
began. The report leaves four points open. The author settled three on 2026-12-03, from a worksheet with no
times in it:
- "smooth" means no prime factor above 7;
- the smallest prime is split off first;
- a composite length with a prime factor that needs Bluestein is still split by Good-Thomas.

The fourth, that Bluestein's power of two is halved down to the module of length 8, follows the arrow in the
report's flowchart. The coding assistant worked out the 20 trees by hand from these rules, and they were
committed before B0's code (`3e2ab26`). No rule of B0 looks at a cost or a time.

**Results it can affect.** Every outcome that compares a planner with B0. Knowing a test length's time could
in principle have steered the three choices. Nothing shows that it did: the third follows the report's text,
the first comes from the largest prime with a module, 7, and the second is a fixed convention.
`docs/planners/b0.md` gives the reasons. Every outcome is reported as written, as §0 requires.

## 9. B3m times the pieces of a candidate, with no spin

**What changed.** §6 says that B3m is "a DP over B2's states and candidates in which each candidate
of each state is timed in its context through the harness's in-context timer: the median of 3
batches by §3's batch rule, each after one untimed call". Entry 4 puts a 100 ms spin before each of
those 3 batches and one in the probe that sets m. From this entry, for B3m, and for B4 where the
last bullet says:
- **Pieces, not whole candidates.** B3m is B2's DP over contexts (`docs/planners/b2.md` §4 and §5)
  with every cost that B2 predicts measured instead. What B2 costs as one list of ops, except the
  bounds it puts on `rader()`'s trees, B3m times in its context. These are the **pieces** of
  `planner/node_ops.hpp`:
  - a leaf;
  - a codelet pass with its twiddles;
  - the CMUL before or after a pass that is not a codelet, whose tree is a child;
  - a Rader or Bluestein node's pre, mid and post ops together;
  - the fused kernel pass;
  - an adapter's COPY;
  - at the root, a pass of an M1 tree.

  At the root B3m also times whole, with no bound, each tree that `good_thomas()` or
  `good_thomas_ct()` writes, and each tree that `rader()` writes, its padded M as §6 chooses them,
  with and without fuse. These are timed as pieces are.
- **A candidate's time** is the sum of its own pieces' times and its children's times, each child's
  being B3m's best in the child's context.
- **A piece's plan.** It holds the piece's ops, with the region they read first as IN and the
  region they write last as OUT (IN_PLACE when the two are one), and its header n is the larger of
  their extents. Where the piece's ops alone break a load rule (`docs/format.md` I1 or F1), the ops
  added to meet it are fixed in `docs/planners/b3m.md` before E0's rehearsal, and are timed with
  the piece. A piece with no such plan has no time. §3's Memory rule applies to a piece's plan as to
  a candidate's.
- **Shared within a part.** A piece is timed once in each E0 or T0 part, and once per length in a
  rehearsal, for each distinct list of op shapes. B2's cost of a piece depends on that list alone,
  and the time stands wherever the same list occurs. Nothing is shared between parts or lengths.
  The piece runs in one instance of its context, which b3m.md fixes (for a mapped side, which map);
  its buffers are placed for each batch as §3's Memory rule says.
- **Timing.** B3m times each piece through the harness's in-context timer. Its probe and its 3
  batches each follow one untimed call, with no spin.
- **Flags.** A piece's batches take flags 1, 3 and 5. A flagged batch is re-run at once, after a
  fresh untimed call, up to 3 times, as §3 re-runs a batch. Flag 2 is not applied to them: its
  reference is the top clock, which a batch with no spin before it may not hold.
- **A piece's time** is taken over its batches that are not still flagged: of 3, the middle one; of
  2, their mean; of 1, that one. A piece with none has no time. A piece with no time, for want of a
  plan or of a batch, leaves out every candidate whose pieces include the same list, and each is
  listed. If no candidate is left at N's root, B3m has no plan at N.
- **Ties.** Below the root, ties go to B2's fixed order (b2.md §4), which departs from §6. At the
  root they go to the smaller plan bytes, as §6 says.
- **Format caps.** B3m never lowers a tree below the root, so it cannot leave out a candidate whose
  tree has no plan in its context, as entry 6 says. It follows entry 6's rule for B2 instead: it
  asks `lowerable` about the tree it chose, and if that is refused, B3m has no plan at N.
- **Rehearsal mode.** A piece runs untimed, the B1′ count of its own ops standing in (scaled as §2
  says), when any of these is a test length:
  - the length of its node;
  - the radix of any DFT op that it runs;
  - its header n.

  For pieces this extends entry 10's rule. In E0 and T0, as entry 10 says, a piece's plan times N
  alone, whatever the radix of its DFT ops.
- **Ledger.** B3m writes one line per timed piece, not per candidate: its node, context, piece, plan
  hash, m and the three batch times, with each try's flags and frequency. Entry 4's second report of
  planning time counts no spin for a piece.
- **Reported.** The share of piece batches more than 2% from their part's preflight reference
  frequency, with first tries and re-runs counted apart. It is given for E0 and for T0, after the
  last part has ended and every part is pushed.
- **B4** keeps its earlier meaning. Where §6 says "timed as B3m times a candidate", each plan is
  timed whole through the in-context timer, with entry 4's spins. Its batches take flags 1, 2, 3
  and 5, and are re-run, combined and left out as a piece's are.

This departs from entry 4 for B3m: it no longer measures in the state that T is measured in.

**Why.**
- **Whole candidates cannot be timed.** B2's candidates include every ordered factorisation of a
  split (b2.md §4). Its DP stays small because a split's cost adds up over its rests. Timed whole,
  each factorisation is a candidate of its own. At 604801, a length of E0's rehearsal, the
  convolution's context with M = 604800 alone has 61 555 638 DIT and DIF factorisations (counted in
  the plan space).
- **Pieces with entry 4's spins cannot be timed either.** Over the 160 train lengths, B2's DP with
  §6's M costs 9 915 351 distinct op-shape lists, counted per length (8 Dec, and again 10 Dec;
  nothing timed). The count leaves out the root trees costed whole and includes the bounds of
  `rader()`'s, so it is near, not exact. At 0.4 s of spin each that is 1 102 hours. For the nine
  lengths of E0's rehearsal, which sets the time limit of one E0 or T0 part, it is 423 hours.
  Test-A's lengths sit beside the train lengths in every block of five (§1), so E0 would be about
  as long.
- **No grouping keeps the top clock for less.** The P-core clock drops to its low level a few ms
  into FFT work after a spin (entry 4). Holding it high costs a 100 ms spin every few ms of FFT
  work, tens of times the work, however the pieces are grouped.
- **Without the spin**, E0's B3m costs its probes, its calls and the building of its piece plans.
  At an assumed 2 ns per element per call, the probes and calls come to about 23 hours over the
  train lengths and 18 for the rehearsal. The rehearsal measures it on train lengths before E0.
- B3m's own times are not outcomes. Every plan B3m chooses is timed again in E1 to E3 (T1 to T3)
  under the full procedure, entry 4's spins included. A measuring planner run on this Mac meets the
  clock as B3m now does.

**What it costs.** B3m's choices are less exact than §6 meant.
- A candidate's time leaves out how its pieces interact, such as the cache state one pass leaves
  for the next.
- Each piece's time carries its own call overhead and starts from its own warm cache. This
  penalises candidates made of more pieces. At the root, the trees timed whole are compared against
  sums of pieces.
- Pieces run at either of the clock's two levels, 4.415 and 4.043 GHz (entry 4), so two pieces can
  differ by up to about 9% for the clock alone. With no pause, entry 4 found flag 2 on 264 of 978
  first tries of whole plans. For pieces it is not measured. The rehearsal's ledger shows it for
  train lengths, and the reported share shows it for E0 and T0.
- B3m never times a whole tree below the root, so it can choose a tree whose pieces are fast alone
  and slow together. B4 times its top-level choices whole.

**Results it can affect.**
- **B3m's choices** at every test length, and B4's through B3m's children (entry 11). Through them:
  best_N^(−s), G with its guard and interval, regret, the per-length table of B3m against B2_1, and
  their test-B counterparts.
- **The candidates B3m leaves out** at each N, and the N where B3m has no plan (entry 6).
- **Planning time and break-even calls.** B3m's planning time has no spins, so the second report
  subtracts nothing for its pieces. Against entry 4's procedure this favours B3m.
- **The rehearsal's duration**, and through it the time limit of one E0 or T0 part.
- B3m as §6 writes it, each candidate timed whole, cannot be run, with or without entry 4's spins.
  No E0 or T0 runs under it, so outcomes under it cannot be computed, and the report says so next
  to each.

None of this has been computed: B3m does not exist yet, and no test length has been timed.

## 10. What B3m and B4 time while planning N times N alone

**What changed.** §2 says that a length N is timed when a program measures the run time "of a plan
whose top-level transform has length N, or of a node of such a plan in its context". B3m and B4
time candidates of N in their context (§6), and B3m times each piece of a node (entry 9). Two
lengths besides N can be read into such a run:
- **The node's own length.** The prereg reads a node timed in its context as timing the node's
  length too: §2's Kernels bullet needs an exception for the radix-8 codelet "at in-parent
  strides, in train-length parents", and `bench/context.hpp` counts a pass timed in its context as
  "timing its radix". The nodes of N's search can have a test length of the other set as their
  own.
- **The plan's header n.** Format v1 has no root batch count (`docs/format.md` §2): a plan's IN
  and OUT are exactly its header n long. So a candidate in its context runs as a plan whose header
  n is the context's whole extent, as `fcp_context` does. Through splits and Good-Thomas nodes that
  is the root's N. Under a Rader or Bluestein node of length n and extent E, a transform of length
  M has extent (E/n)·M (`planner/node_ops.cpp`), which can be a test length of the other set
  although neither N nor M is.

Read either way, E0 would time test-B lengths, which §2 allows only in T0 to T3, and T0 would time
test-A lengths, which §2 allows only in S1 to S3 and E0 to E3.

**The rule.** In E0 and T0, every plan that the in-context timer runs while B3m or B4 plans N, with
its probe and its batches, times N alone, whatever its header n and whatever the length of the
node it holds. Its ledger line names the node and the context, from which both follow.

In rehearsal mode a plan in context runs untimed, its B1′ count standing in, when its candidate's
length or its header n is a test length. The header n is new: rehearsal mode as written covers
only "a node whose length is a test length". It is the more cautious reading of §2's first clause
outside eval mode.

**How often.** Counted from the plan space's rules (`docs/planners/plan-space.md`) and §6's choice
of M, from the lengths alone. No planner was run and nothing was timed.
- **E0.** B3m's search holds a node of a test-B length at 139 of the 158 test-A lengths, a pass of
  8 at 123 of them. It holds a context with a test-B extent at 70.
- **The root's own convolution.** At 34 test-A lengths (21 primes, and 13 composites through
  Bluestein) a root candidate has a convolution length M that is a test-B length: 29's Rader
  transform has M = 28. That transform runs in context (M, 1, 1), unmapped, out of place
  (`transform_context`), which is the root context of M's own plan. So E0 times root candidates of
  18 test-B lengths as T0's B3m will time them: 28, 50, 52, 84, 112, 120, 320, 504, 875, 1152,
  3375, 4096, 9450, 32768, 122472, 122880, 229376 and 262144.
- **T0.** B3m's search holds a node of a test-A length at 74 of the 80 test-B lengths, and a context
  with a test-A extent at 38.
- **Rehearsal.** The header n adds untimed plans at 2 of the 9 lengths of E0's rehearsal, 216091 and
  465761.

A piece's plan can have yet another header n, such as one of Rader's or Bluestein's copies, so
these counts are the least.

**Why.** Under either reading B3m and B4 could time no candidate that holds such a node or context,
at no fewer than 142 of the 158 test-A lengths, 123 of them for a pass of 8 alone. They would not be
the measured planners of §6. Each such run measures part of a candidate of N, to plan N, in N's
slot. The loader never checks that a plan's ops compute a transform of its header n, and these do
not.

**Test-B without the 18.** Test-B results are also reported without the 18 test-B lengths whose
root candidates E0 times, as they are without N = 8 (§2).

**Results it can affect.**
- **B3m's and B4's choices** in E0 and T0, and through them best_N^(−s), G with its guard and
  interval, regret, the per-length tables that include B3m, and their test-B counterparts. Under
  either reading those candidates could not be timed at all. No E0 or T0 runs under it, so outcomes
  under it cannot be computed, and the report says so next to each.
- **Planning time and break-even calls** include these runs.
- **Rehearsal.** B3m's and B4's choices at 216091 and 465761, the rehearsal's duration, and through
  it the time limit of one E0 or T0 part.
- **What a reader can see.** E0's ledgers are pushed, and may be read, after E0, before
  `analysis-frozen` and T0. They hold times of test-B nodes in test-A contexts, and the root
  candidates of the 18 lengths above. Every planner is frozen at `model-v1`, before E0, and T0's
  B3m and B4 measure afresh, so no plan of a test-B length depends on them. A reader could in
  principle form a prior about test-B from them, as entry 1 says of its durations. No decision
  depends on test-B (§2).

None of this has been computed: B3m and B4 do not exist yet, and no test length has been timed.

## 11. One top-level choice of a split, for B4

**What changed.** §6 says that above 5,000 plans "B4 is restricted-exhaustive: every top-level
choice (algorithm, split, and M as for B3m) is timed, with each child planned by B3m". It does not
say what one choice of a Cooley-Tukey split is. Read as every ordered radix list at the root, DIT
and DIF (`docs/plan.md` §3, candidate 3), B4 cannot be run at the larger lengths (below). From this
entry:
- **Cooley-Tukey.** One top-level choice is the order, DIT or DIF, and the first radix r₁. The rest
  of the split, its later radices and the tree of every pass, the first included, is what B3m
  chose for that order and r₁. Each choice is timed whole, once.
- **Good-Thomas.** One top-level choice stays a whole ordered list of pairwise coprime factors
  (candidate 4), each factor planned by B3m.
- B4 still times every plan of an N with at most 5,000 plans. Where §6 is silent on another choice,
  for example whether a fused Rader is a choice apart from an unfused one, the code frozen by
  `model-v1` is the definition, as the prereg's opening notes say.

**Why.** Counted from the plan space (`docs/planners/plan-space.md`), from the lengths alone, at
entry 4's 0.4 s of spin per timed candidate:
- **Every ordered radix list.** The root of 663552 (train) has 42 902 334 DIT and DIF splits and 2
  Good-Thomas lists: about 199 days of spin. The largest test-A count is 20 293 760 (94 days) and
  the largest test-B one 57 026 274 (264 days). Splits and Good-Thomas lists together pass 5,000 at
  32 train, 28 test-A and 16 test-B lengths, and their spin passes a day at 8 test-A and 8 test-B
  lengths.
- **(order, r₁).** A split has at most 354 top-level choices at any listed length. Good-Thomas has
  at most 74 ordered factor lists at a test-A length, and 540 at the one train length and the one
  test-B length with five distinct prime factors.

(order, r₁) is the binary choice of a measuring planner such as FFTW's, whose rest is a problem of
its own.

**Results it can affect.**
- **B4's choice** where the two readings differ: where the root has a split and some first radix
  leaves more than one rest. That is 87 of the 158 test-A lengths and 44 of the 80 test-B ones. At a
  prime the root has no split, and elsewhere every first radix leaves one rest. Through B4's
  choice: best_N^(−s), G with its guard and interval, regret, planning time and break-even calls,
  and their test-B counterparts. No E0 or T0 runs under the other reading, so outcomes under it
  cannot be computed, and the report says so next to each.
- **Rehearsal.** At 516698 B4's split choices fall from 1 080 to 60, and at 966056 from 2 150 to 60.
  That changes the rehearsal's duration, and through it the time limit of one E0 or T0 part.

None of this has been computed: B4 does not exist yet, and no test length has been timed.

## 12. A candidate that has gone missing is not timed again

**What changed.** §3 says "In each round, every candidate of N runs once", and that a batch whose
re-runs are all flagged leaves the cell (session, N, candidate) missing. A missing cell stays
missing whatever its later rounds give, yet as written it is still timed in every one of them. From
this entry, in S1 to S3, E1 to E3 and T1 to T3 and their rehearsals:
- Once a kept round leaves a candidate's batch flagged after its three re-runs, that candidate is
  not timed in the rounds of N that follow. The others go on, shuffled among themselves.
- A round that is re-run whole, for flag 4 or 6, stops no candidate: only a round that is kept
  makes a cell missing.
- If every candidate of N has gone missing, N ends there.
- Void rule (b) counts the batches that ran.

**Why.** Most of an E session would be spent on cells that are already missing. c has been 0 in every
run so far, so one context switch flags a batch. In the ledgers of Stage B's runs 1 and 2 (train lengths), 88% of the
12 569 batches whose calls took 0.2 s or more had a switch, against 2.7% of the 224 807 that took
under 0.1 s. A plan that slow loses a round early, and would then be run up to four times in each
round left. The next figures are modelled from those two ledgers, with Stage B's random plans in
the audit sample's place and the test sets' counts of lengths:
- 42% of the random plans above N = 131 072 would go missing in 31 rounds, and 8% of all random
  plans.
- An E session would take about 31 hours as written and about 14 under this entry. A T session
  would take about 17 and about 7. Nearly all of the difference is at N above 131 072.

**Results it can affect.**
- **Which cells are missing** is decided by the same flags and the same rule as before, at the
  moment the cell goes missing. No outcome of §5 or §6 uses a time of a missing cell, so none loses
  a time it would have used.
- **The other candidates' times.** Later rounds are shorter, so flag 4's window is shorter too,
  though never under 1 s, and the shuffles and buffer offsets drawn after a candidate stops are
  other draws of the same generator. The rule is the same for every planner's plan and looks at
  flags alone.
- **Void rule (b).** In the model, the share of an E session's batches still flagged falls from 2.9%
  to 0.2%, because the batches left out were mostly flagged ones. The limit is 10%, so (b) is a
  little less likely to void an attempt. `void.tsv` also bounds (b) as written: the share if every
  batch left out had passed, and if none had (5.6% in the model). Where the limit lies between the
  two, (b) as written is reported as unknown.
- **As written.** The rounds without the missing cells are the only ones run, so no outcome can be
  computed exactly as written. The report says so first, for every outcome of these slots, and then
  gives the outcome under this entry.
- **Rehearsals**, whose durations and longest waits the watchdog's time comes from.

E0 and T0 have no rounds, and are not affected. No test length has been timed.

## 13. A length lost to round flags is timed again once the Mac is quiet

**What changed.** §3 says that "If every re-run of a round is flagged, every cell of that N in that
session is missing". From this entry, in S1 to S3, E1 to E3 and T1 to T3 and their rehearsals, such
an N is timed again within the same attempt:
- **The wait.** The harness sleeps in windows of 30 s. Each window's host load is measured as flag
  4's is. The wait ends once 10 windows in a row were at or under h, or after 3 hours. The waits of
  one attempt end after 8 hours in all.
- **The next try.** It opens with a battery read and a 10 s spin. Then N is timed as §3 says, from
  its probes, with the attempt's generator going on from where it was. Every candidate starts
  afresh, those that entry 12 had stopped in the lost try included.
- **The limits.** N gets at most three tries. Once less than one window of the 8 hours is left, a
  lost N is not timed again.
- **What counts.** Only the last try's cells count. If it is lost too, every cell of N is missing,
  as §3 says, and (c) counts N as missing.
- **What decides.** The round flags alone, inside the harness. No candidate's time is read to decide
  it, and none is shown.
- **The record.** Every try's batches are in the ledger and count in void rule (b). `tries.tsv` has
  one row per try, and `waits.tsv` one per window, with its host load.
- **The watchdog.** No batch ends during a wait, so each window that ends counts as a batch ending
  for rule (d)'s watchdog, whose time is never under 120 s.

The length of a window, the number of windows, the limits and the number of tries are fixed at
`model-v1`, like c and h. An N that kept its rounds is not timed again, even if some of its
candidates went missing.

**Why.** Stage B's runs 1 and 2 lost 93 and 97 of 160 train lengths this way. Nearly all fell
while two of macOS's Spotlight tasks ran, from 05:20 to 06:23 and from 07:22 to 08:58 at the latest,
at the same times on both mornings (`docs/stage-b.md` §7, §9). An E session takes about 14 hours
(entry 12), so most would run through both tasks. Void rule (c) allows 10% of the lengths to be
missing, so most attempts would be void, and a slot has three. Turning Spotlight's tasks off would
change the author's Mac for the sake of the result. `fcp_stageb` has had this rule since
18 December, with the same numbers.

**Results it can affect.**
- **Which N are present**, and so every outcome of §5 and §6 from S, E and T slots. More N are
  present, and fewer attempts are void under (c).
- **Which cells of N are present.** A candidate that went missing in a lost try can be present in the
  next.
- **The times at an N that was timed again.** They are taken later in the attempt, after a wait in
  which the harness slept for 5 minutes to 3 hours, so the Mac may be cooler or warmer than at other
  N. Every candidate of that N, the twin included, is timed after the same wait, so comparisons
  within N are made as at any other. The report lists each N timed again, with its tries.
- **Void rule (b)** also counts the batches of the later tries.
- **No planner is favoured by the choice to try again.** Flag 4 looks at other programs, and flag 6
  at the sentinel, which is a fixed plan of a train length.
- **As written.** An N whose first try was lost is missing. `void.tsv` gives (b) and (c) as written,
  from the first tries alone.
  - If either would have voided the attempt, the slot would have been run again as written, and it
    was not. Every outcome as written that needs the slot is then reported as not computed, with
    this reason. The same holds if (b) as written is unknown.
  - Otherwise every outcome is reported first with those N missing, computed from the same files,
    and then under this entry. Entry 12 applies to both.
- **Rehearsals**, as for entry 12.

E0 and T0 have no rounds, and are not affected. No test length has been timed.

## 14. Two details of B3m: ties inside a family at the root, and how what it leaves out is listed

**What changed.**
- **Ties at the root.** §6 gives ties to the smaller plan bytes. Entry 9 keeps that at the root and
  lets ties below it go to B2's fixed order. The root's candidates come in families: a leaf of each
  kind, the trees of M1 passes, the splits, the Good-Thomas nodes, the convolutions and the
  adapters. Each tree that `rader()`, `good_thomas()` or `good_thomas_ct()` writes is a family of
  its own. From this entry, a tie between two families goes to the smaller plan bytes, and a tie
  inside a family that the DP builds from pieces goes to B2's order, as below the root. A tied tree
  that has no plan in format v1 has no bytes to compare, and loses.
- **The list of what is left out.** Entry 9 says that a piece with no time "leaves out every
  candidate whose pieces include the same list, and each is listed", and entry 6 that the number
  left out at each N is reported. From this entry, what is listed and counted is each piece, or tree
  timed whole, that has no time. B4's top-level choices that have no plan in format v1 are counted
  and not listed. The number of B3m's candidates that hold a piece with no time is not given.

**Why.**
- Comparing every tied candidate of a family by bytes would need each one built and lowered, and a
  family can have millions. Times are in ps, and a candidate's is a sum over its pieces, so an exact
  tie is rare. In 2 200 made-up runs with each time on the clock's 24 MHz tick, 10 had a tie at the
  root, and in none of them did a tied candidate have smaller bytes than the one chosen.
- One piece can be part of millions of candidates. The DP adds their times up by suffix and never
  forms them one by one, so it cannot list them.

**Results it can affect.**
- **B3m's choice** at an N with an exact tie inside a family at the root, and through it B4's
  children, best_N^(−s), G, regret and the table of B3m against B2_1. The tied candidates have the
  same measured time, so neither is the better choice by the rule.
- **The report** of what B3m and B4 left out. No outcome of §5 or §6 is computed from it.
- **As written.** A run of E0 does not keep every tied candidate, so whether an N had such a tie is
  not known afterwards. The report says so.

B3m has timed train lengths only in smoke runs, and no test length has been timed.

## 15. B3m's pieces take flag 2

**What changed.** Entry 9 says that a piece's batches "take flags 1, 3 and 5", and that "Flag 2 is
not applied to them: its reference is the top clock, which a batch with no spin before it may not
hold." From this entry, in E0, T0 and their rehearsals, a piece's batches take flag 2 as well, at
its value at `model-v1`. So do the trees that B3m times whole at the root, which entry 9 times as
pieces are. A batch flagged on it is handled as entry 9 says for the other flags: it is re-run at
once, after a fresh untimed call, up to 3 times, and a piece whose batches all stay flagged has no
time. Nothing else in entry 9 changes. B4's batches take flag 2 already.

The report keeps entry 9's share of piece batches more than 2% from the reference. Next to it, it
gives the piece batches that carried flag 2, first tries and re-runs apart, those still flagged
after their re-runs, and the pieces left with no time for want of a batch.

The rehearsal's parts at 216091 and 404213 ran before this entry. They are kept, and reported under
entry 9 alone. E0's other seven rehearsal lengths run under this entry.

**Why.** Entry 9 left flag 2 off when its value was 2%, and a batch with no spin runs at the clock's
low level, 4.043 GHz, about 8% under the reference. Since 16 Dec its value is 10%
(`docs/stage-b.md` §8), which keeps the low level: at 216091, 0.45% of the rehearsal's 345 075
piece batch tries fell outside it.
- **The clock fell further.** At 404213, 15.3% of the 706 475 tries were more than 10% under the
  reference, some at under half of it, and 32 336 of the 234 048 timed pieces took their time
  from a batch more than 3% under the low level. Flags 1, 3 and 5 caught none of these batches,
  so none was re-run.
- **It came and went.** In ledger order, the share of slow tries rose from 1% to 10% over the
  part's first half, reached about 55% for a tenth of the part, then stayed near 13%. It was the
  same at every context size, so it does not come from the plans' memory traffic. The power log
  shows no sleep, wake, adapter or thermal event in those hours. The system log shows Spotlight's
  indexer, `mds_stores`, logging about 100 times its usual volume from 06:40 to 07:00, near the
  peak, and macOS's media analysis in bursts through the part. S1 and the null control, run from
  02:02 to 04:41 that night, had 24 batches more than 3% under the low level in all. Other
  programs' work is the likeliest cause, and E0 has no flag for it. The Mac is a fanless MacBook
  Air M4, so heat is not ruled out. Neither was tested.
- **Why it matters.** A piece's time from such a batch can be twice too long. B3m sums its pieces'
  times, so a slow stretch can steer its choice. E0's parts run for up to about ten hours, at
  lengths up to 966 056. Every batch of a whole plan in the S, E and T slots takes flag 2; this
  gives pieces the same check.
- **What it reads.** Flag 2 reads the clock a batch ran at, its cycles over its span, and not its
  time per call. No candidate's time decides a re-run.

**What it costs.**
- **More pieces may have no time.** At 404213 a try outside the band was followed by another 62% of
  the time, and 12 106 pieces had every try outside it. In such a stretch re-runs often stay
  flagged. A piece with no time leaves out every candidate whose pieces include its list (entry 9),
  and each is listed (entry 14). If none is left at N's root, B3m has no plan at N.
- **Longer parts.** Each re-run adds an untimed call and a batch. The rest of E0's rehearsal
  measures how much.

**Results it can affect.**
- **B3m's choices** at every test length, and B4's through B3m's children (entry 11), with every
  outcome that entry 9 lists as following from them. T itself is not: each plan B3m chooses is
  timed again in E1 to E3 (T1 to T3) under the full procedure.
- **The candidates B3m leaves out** at each N, and the N where it has no plan.
- **Planning time and break-even calls**, through the re-runs.
- **The rehearsal's duration**, and through it the time limit of one E0 or T0 part.
- **Entry 9 alone.** B3m makes its choices as it runs, from the batches it has. No E0 or T0 runs
  under entry 9 alone, so outcomes under it cannot be computed, and the report says so next to
  each.

No test length has been timed.

## 16. A plan timed while other programs work is timed again once the Mac is quiet

**What changed.** Flag 4 (§3) is a round flag, and E0 and T0 have no rounds, so nothing the
in-context timer times there is checked for other programs' work. From this entry, in E0, T0 and
their rehearsals, every plan that timer times takes such a check: B3m's pieces and the trees it
times whole at the root, and B4's plans timed whole.
- **The check.** When a plan's last batch ends, host load is read as flag 4's is, over the window
  that ends then and lasts the longer of the plan's timing, from its probe, and 1 s. Above h, the
  timing carries flag 4.
- **The wait.** A timing with flag 4, or one that left its plan no batch (entries 9 and 15), is
  followed by a wait. The timer spins, as a round's pause does, in windows of 1 s, each with its
  host load read the same way. The wait ends once 5 windows in a row were at or under h, or after
  30 minutes; a window that ends past them still counts.
- **The next timing.** The plan is then timed again, from its probe, with the part's generator
  going on from where it was. A plan is timed at most 3 times. Only its last timing counts: its
  batches give its time as entry 9 says, and a third timing counts even with flag 4.
- **What decides.** The host load and the batches' flags alone. No plan's time is read to decide
  it.
- **The record.** Every timing is a line of the ledger, with its host load and the wait before
  it. The report gives, for each part, the timings with flag 4, the plans timed again and why, the
  waits, their seconds and those that reached 30 minutes, and the plans whose counted timing
  carried flag 4.
- **The watchdog.** No batch ends during a wait, so each window that ends counts as a batch ending
  for rule (d)'s watchdog, as in entry 13.

The window, the number of quiet windows, the wait's limit and the number of timings are fixed at
`model-v1`, like h. Rehearsal parts run before this entry's code are kept as they ran: so far
those at 216091 and 404213.

**Why.**
- **E0 has no check for other programs.** The S, E and T slots have flag 4. In S1 and the null
  control, run from 02:02 to 04:41 on 21 Dec, 74 of 5 063 and 60 of 5 023 round tries took it, in
  41 and 38 bursts more than 10 s apart, about 30 to 37 an hour. Entry 15 found that the slow
  pieces at 404213 most likely came from other programs' work.
- **Flag 2 sees only the clock.** Work on the other P-cores shares their cache and the memory
  with a piece, and can slow it at a normal clock. At 404213 the pieces whose three batches all ran
  inside flag 2's band spread about as much in the busy stretch as elsewhere: the median gap
  between a piece's fastest and slowest batch was 1.2% to 1.6% in every twentieth of the part. So
  the night shows no sign of this. The check guards against it.
- **A re-run at once falls in the same stretch.** At 404213, 12 106 of the 234 038 timed pieces
  (5.2%) had all three batches more than 10% under the reference. Under entry 15 each would be
  re-run within milliseconds, while the Mac was still busy, and could be left with no time. Timed
  again once the Mac is quiet, it can keep one.
- **Spinning, not sleeping.** After a sleep the scheduler can leave the thread on an E-core for
  seconds, which is why entry 13 spins 10 s after its waits. A wait spent spinning keeps the thread
  on its P-core and as busy as it is while B3m plans, so the next timing starts as the others do.

**What it costs.**
- **Longer parts.** On a night like 21 Dec, about 30 to 37 waits an hour of 5 to 10 s each: 2.5 to
  6 minutes an hour, 4% to 10%. A long stretch of other programs' work is waited out. Stage B's
  runs saw two of Spotlight's tasks each morning, of about 1 and 1.5 hours (entry 13). A plan
  waits at most about an hour, so such a stretch can stall a part for as long as it lasts.
- **The time limit of one E0 or T0 part** is still to be set from the rehearsals. The lengths
  they run under this entry include the waits, so the limit will too.

**Results it can affect.**
- **B3m's and B4's choices** at every test length, with every outcome that entry 9 lists as
  following from them. T itself is not: each plan they choose is timed again in E1 to E3 (T1 to
  T3) under the full procedure.
- **The candidates B3m leaves out** at each N, and the N where it has no plan.
- **Planning time and break-even calls.** The waits and the timings again fall inside B3m's and
  B4's planning. Both are reported as measured, and as measured less the waits, counted from the
  ledger, as entry 4 reports its spins.
- **The part's duration**, and through it the time limit of one E0 or T0 part.
- **Entry 15 alone.** B3m and B4 make their choices as they run, from the timings they have. No
  E0 or T0 runs under entry 15 alone, so outcomes under it cannot be computed, and the report says
  so next to each.

No test length has been timed.

## 17. E0's and T0's parts read the battery while they run, and sleep is recorded

**What changed.** Entry 5 has every session read the battery and the adapter before each length
and once at the end. An E0 or T0 part has one length, so that was one read as it starts and one as
it ends. From this entry:
- **Reads during a part.** An E0 or T0 part, or its rehearsal, also reads them once 60 s have passed
  since its last read, at the next point where it checks its time limit: after a planner's call, a
  ledger line, a window of entry 16's waits, or an accuracy check. No read falls inside a timing.
  Each is a row of `power.tsv` (kind `during`), written at once.
- **The report.** These reads count in entry 5's share like the others. Those that leave the
  condition one after another are one line: from when to when, how many, and the range of their
  values.
- **Sleep.** The end record of every S, E and T slot and part gives the seconds the Mac slept
  since the attempt's opening (`slept_s`), and the report says so from 1 s on. The harness's
  clock stops in sleep, so no other time in the record shows it.

As in entry 5, all of this is information. No threshold applies, and no attempt or part is voided,
re-scored or repeated for it. Rule (d) is unchanged.

**Why.** In the rehearsal at 966056 on 25 and 26 Dec the charger came out between 21:07 and 21:23,
by the system's power log. The part ran on the battery until 02:51, when it was at 1% and the Mac
went to sleep for 18 026 s. On the charger again, the part went on by itself and ended at 15:42.
Its two reads, at the start and at the end, were both in condition. So its report said "2 reads,
2 distinct updates, 2 in condition, share 1.0000", and nothing in its record showed the five and a
half hours on the battery or the five asleep.

**Results it can affect.**
- **Planning time and break-even calls**, by the reads that fall inside B3m's and B4's planning.
  The 18 reads of the nine rehearsed parts took 0.4 to 2.7 ms each, so one a minute adds less than
  0.01%. They are not subtracted.
- **No plan's time, and so no choice.** A read comes between two timings, and each timing starts
  from its own probe. It draws nothing from the part's generator and decides nothing.

The nine rehearsed parts of E0 ran before this entry's code, and are kept as they ran.

No test length has been timed.

## 18. The rehearsals' pushes were added to the provenance page late

**What changed.** §0 says that after each push of a start record or an attempt's ledger, its commit
SHA and GitHub's push time are added to `docs/prereg-provenance.md` within a day. §2 has each
rehearsal run "the start record, pushes, ledger and void checks", so the rule covers the
rehearsals' pushes too. The twelve rehearsal attempts, pushed from 20 to 26 Dec 2026, had no rows
until 26 Dec. Of their 24 pushes, 21 were added after more than a day.

**Why.** The rule was read as one for the evaluation's slots. It was noticed when the rehearsals'
branches were merged.

**The fix.** All 24 pushes are on the page, with the times from GitHub's activity log. The log
shows one creation of each branch and only pushes after it, so no record was rewritten. The
commits are in `main`'s history, unchanged.

**Results it can affect.** None. The rehearsals are train data and decide no outcome. What they set,
the watchdog's time and the time limit of a part, was read from the ledgers themselves.

No test length has been timed.

## 19. Automatic macOS updates were still on when `model-v1` was pushed

**What changed.** §3 says that automatic macOS updates are off from `model-v1` until `freeze-end`.
When the tag was pushed, at 2026-12-26T22:06:41Z, the Mac was still set to install macOS updates by
itself. The author turned the setting off about half an hour later: it was read as off at
2026-12-26T22:35:36Z, by the Mac's clock.

**Why.** Only the author changes that setting, and nothing that was run before the tag reads it,
`fcp_freeze check` included. It was noticed a few minutes after the push.

**The fix.** The setting is off. The script that starts the evaluation's slots, kept outside the
repository, now refuses to start one while it is on. No slot had started, and no update was
installed in between: the Mac still ran macOS 26.6.2 (25G83), installed on 2 Sep 2026.

**Results it can affect.** None. No test length had been timed.

## 20. S1's total time was seen before S3

**What changed.** §3 keeps S1 to S3 blind until S3 has ended: no time from them is shown to a
person. On 28 Dec 2026, about five hours after attempt S1-1 had ended and been pushed, the coding
agent that drives this work printed the attempt's `end.tsv` to see how it had ended. That file gives
the attempt's whole wall time, and how long it waited for a quiet Mac. Reading 11 of
[eval.md](eval.md) counts a slot's duration as blind too.

**What was not seen.** No time of a length, a plan or a batch, and no ratio. The total covers every
candidate at 158 lengths together with the waits, so it does not say which planner was faster. The
page of push times gives much the same total: S1's start record and files were pushed 1 h 59 min
apart.

**The fix.** After an attempt, only `void.tsv` and the launcher's verdict are read until its set
opens.

**Results it can affect.** None. The code, the plans and the limits were frozen by `model-v1`, and
nothing was changed or decided from it.

## 21. The launcher's own work kept the Mac too busy to start a part of E0

**What changed.** `fcp_launch` dates each attempt's push from GitHub's activity list: it looks for
the earliest push that holds the attempt's commit ([eval.md](eval.md) §4). At `model-v1` it asks git
once for every pair of an attempt and a push. With 69 of E0's 158 lengths done that was 9 456 calls,
done just before `fcp_slot` reads the 15-minute load average, and it grows with the square of the
number of parts. From the next attempt after this entry is pushed, the launcher runs from commit
`7c6c75a5d0c4b8db21af54bb9da502347c5fbd4a` on the branch `post-freeze`, which asks once per push. §2
allows such a fix: it changes no threshold and no file that a headline binary reads.

**Why.** No part of E0 started after 2026-12-30T17:30Z. Until 2026-12-31T19:17Z the preflight failed
14 times: 12 times on the load, at 1.53 to 1.67 against the limit of 1.5, once on pageouts alone and
once on the battery. The launcher was not the only cause. The author's script that waits for a quiet
Mac, kept outside the repository, repeated the same work while it waited, and made a RAM disk just
before each start. It has been mended too. No attempt had started, so none was lost or void.

**The fix.** One `git rev-list` per push lists what that push holds. On all 9 456 pairs of the real
records it gives the same answer as before, and both launchers print the same table of what may
start. One thing is stricter: a git call that fails now stops the command, where it was taken as
"this push does not hold it". New tests count the calls and date pushes that hold several attempts.
A dry run on a virtual clock ran E0 with parts from each launcher in turn. Each attempt's
`launch.tsv` names the tree and the SHA-256 of its launcher. No headline binary is rebuilt.

**Results it can affect.** None. The launcher decides whether a slot may start, by the same rules
and limits as before, and it times nothing. The launcher of `model-v1` started E0's first 69 parts,
and the fix starts the later ones.
