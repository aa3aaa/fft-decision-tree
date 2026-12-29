# Stage B: whole plans timed on train lengths

Status: **PR C of M4, third part.** This is the tool that times Stage B's training plans
(`docs/plan.md` §3, Calibration), and `fcp_fit` (§5), which turns its timings into the six fits.
It times a list of plans it is given. Which plans go on that list (the top 16, the neighbours and
the random plans of [fit.md](fit.md) §4) is decided separately.

- Code: `bench/stageb.*` (the list, the rows and the driver) and `bench/stageb_main.cpp`; the fits
  in `bench/fits.*` and `fcp_fit` (`bench/fits_main.cpp`, §5).
- Tests: `tests/stageb_test.cpp` (`fcp_stageb_tests`) drives the session on a fake clock and times
  nothing; no test runs `fcp_stageb`. `tests/fits_test.cpp` (`fcp_fits_tests`) fits made-up times.

## 1. The rules it keeps

- **Train lengths only.** Every plan's length must be a train length of
  `results/prereg/lengths.tsv`. The tool refuses the whole list otherwise, before anything runs.
- **Plans are timed whole.** Each plan is lowered forward and out of place, as in Stage A and
  `fcp_aa`. No node of a plan is timed on its own (`docs/prereg.md` §2, the node rule).
- **The harness of `docs/prereg.md` §3**, as `fcp_aa` and `fcp_micro` use it:
  - the preflight and the bench lock, run with `--max-load15 1.5` as Stage A is
    ([stage-a.md](stage-a.md), Running it);
  - the sentinel's preflight and deviation 4's guard on the reference frequency;
  - batches, their flags and re-runs;
  - every blob written to a file and read back before each batch.
- **11 rounds**, as agreed for Stage B on 7 Dec, not §3's 31.
- **A length lost whole is timed again** after a wait for a quiet Mac (§3, §10), from 18 Dec. Each
  try of a length keeps §3's rules as they are. `fcp_slot` has the same rule by deviation 13, and
  `fcp_aa` does not have it.
- **A run may be timed in parts**, on different nights (§3, §11), from 19 Dec. No length is split
  between two parts.

## 2. The plan list

```
fcp_stageb --plans FILE --out DIR [--run K] [--max-load15 X]
fcp_stageb --smoke --plans FILE --out DIR
```

The list is tab-separated with the header `n id tree`. Lines starting with `#` are skipped.
- **tree:** the plan's tree in its canonical text (`planner::to_text`), as `fcp_audit` and
  `fcp_accuracy` write it.
- **id:** 1 to 40 of `[A-Za-z0-9_.-]`. It is unique within its length. `sentinel` and `round` are
  reserved.
- **vDSP's entry points:** a tree of `vdsp:dft` or `vdsp:fft` times that entry point of the vDSP
  wrapper, forward and out of place, in place of a plan ([vdsp.md](vdsp.md)). This is for the
  train timing that fixes the wrapper's entry-point rule, whose list is
  `bench/vdsp_rule_plans.tsv`. Such a line has no plan bytes, and `fcp_fit` refuses a list that
  holds one.
- **The cost of the bounds checks:** `bounds:run TREE` times TREE's plan, and `bounds:load TREE` its
  load; `bounds:run-checked TREE` and `bounds:load-checked TREE` do the same on the core built with
  `-fbounds-safety` ([architecture-notes.md](architecture-notes.md) §4). The list is
  `bench/bounds_plans.tsv`. `fcp_fit` refuses such a line too.

Before the preflight, the tool refuses the list (exit 2) if any of these holds:
- a length is not a train length;
- an id appears twice at one length;
- a tree is not one of its length, or has no plan in format v1;
- a `vdsp:` tree names neither entry point, or one that vDSP does not take at its length;
- a `bounds:` line names none of the four, or its tree would be refused on its own;
- two plans of one length have the same bytes, or one entry point or `bounds:` line appears twice at
  a length.
  Plans are compared by a 64-bit FNV-1a hash of their bytes, and in full when two hashes match,
  so the check holds at most two plans' bytes at once (random plans reach 450 MB);
- a length has more than 64 plans. 64 is the most the sample can hold: 16 top plans shared by
  the three seeds, plus 10 neighbours and 6 random plans for each seed.

## 3. The session

The steps are `fcp_micro`'s, with lengths in place of its groups:

0. the load averages, read as the tool starts. The preflight judges this reading, not one taken
   after the refusals: checking the sample's 10 130 plans takes about four minutes of one core,
   which raises the load (§11);
1. the refusals above, `--out` (an existing directory, never under `results/raw` or
   `results/prereg`), and no output file there already;
2. the preflight and QoS;
3. the output files and `config.tsv`'s values in force;
4. the seed `'FCPSTGB1'` + K − 1 for `--run K`, plus 256 for each earlier part;
5. the sentinel's preflight and the reference guard;
6. the lengths in a shuffled order. For each length:
   - a battery read;
   - each plan's probe;
   - 11 shuffled rounds over its plans, with the sentinel opening each round;
   - if the length was lost whole, a wait for a quiet Mac and another try (below).

**A length lost whole** is one where a round's four tries all carried a round flag (4, host load,
or 6, the sentinel), so every plan of the length is missing. In a full run it is timed again,
from its probes (`bench/quiet.hpp`, which `fcp_slot` shares under deviation 13):
1. The session sleeps in windows of 30 s. Each window's host load is measured as flag 4's is
   (`bench/harness.hpp`): the busy time of all cores less the bench thread's own, which is about
   none while it sleeps.
2. The wait ends quiet once 10 windows in a row (5 minutes) had at most 0.5 of a core busy, flag
   4's h. It ends by timeout after 3 hours, or when the run's 8 hours of waits are spent. Either
   way, the length is tried again.
3. The try opens with a battery read (kind `length_retry`) and a 10 s spin. After a sleep the
   scheduler puts the thread on an E-core and can take seconds to move it back (the first A/A
   run, `results/dev/m1-aa-1`), so this spin is longer than the 0.3 s before the sentinel's
   preflight.

A length gets at most three tries. Only the last try's cells are kept, whether it was timed or
lost again; every try's batches stay in the ledger. Once less than one window of the 8 hours is
left, a length lost whole is not timed again. The wait judges nothing: the next try's flags do. A
length that lost only some plans, such as the large ones lost to flag 3 in run 2, is not timed
again. Smoke times each length once.

**A run in parts.** Ctrl-C (or SIGTERM, SIGHUP) stops the run after the batch under way: the tool
removes that length's blobs, writes its files and exits 9. A second Ctrl-C kills it. Another night,
`--continue DIR`, once for each earlier part in order, times what is left:
- A length is finished when its cells are in a part's `cells.tsv` and it has a line in that part's
  `tries.tsv`. The cells are written first, so a run that was killed can be continued too. A length
  lost for good is finished. The length under way when a part stopped is timed again, whole.
- The lengths left are shuffled afresh by the part's own seed. They cannot keep the order the run
  began with: each retry draws from the session's generator, so the draws after a stop are not
  those the run would have made.
- Each part is a session of its own, with its preflight, sentinel and reference, its own three tries
  per length and its own 8 hours of waits.
- The tool refuses (exit 2) parts that are not parts 1, 2, … of one run, and any value in
  `config.tsv` that differs between them and is not a part's own: the Mac's model, its macOS, the
  build type and every threshold must be the same. It also refuses cells that are not of the list,
  a length with some of its plans only, and a run with no length left.
- It does not check that the parts ran the same binary. A rebuilt tool can place the kernels at
  other addresses, so the tool should not be rebuilt between parts (§11).

**Smoke** (`--smoke`) times the first plan of each length for three rounds. It needs only the bench
lock and no fuzz processes, and it reports a failed reference guard instead of stopping. Its
`--out` may not be under `results/`.

**Duration.** A batch costs about 0.11 s: its 0.1 s spin, its untimed call and at least 100 µs of
timed calls. A length with P plans takes about 11 · (P + 1) · 0.11 s, plus its probes. For 160
lengths of 64 plans that is about 4 hours. The large lengths take longer: a plan whose call takes
over 0.2 s is nearly always flagged and re-run. From both runs' ledgers, scaled to the lengths that
run 2 kept, a run that loses no length takes about 7 hours. Waits add up to 8 hours more; in runs 1
and 2 the tasks that host load came from (§9) ran for about 2 to 2.7 hours. The smoke run takes a
few minutes.

## 4. Output

All files are opened "wx" in `--out`; none is ever overwritten.

| File | What it holds |
|---|---|
| `config.tsv` | every value in force (the rule for lost lengths' among them), the preflight, the host, the plan list's path, the part's number, the earlier parts and how many lengths they finished; at the end the order of the lengths, the sentinel, the lengths timed again, the waits and their time, the wall time and the exit |
| `ledger.tsv` | one row per batch, as `fcp_micro` writes it; group is the length's place among the list's lengths, ascending. A try's rows are those of its group from its start in `tries.tsv` to the next try's |
| `cells.tsv` | one row per plan, from its length's last try: n, id, group, m, T in ns (the median over the rounds), cycles and instructions per call, status (`timed`, `missing` or `not_run`), and the tree |
| `power.tsv` | the battery reads: the preflight's, one before each try of a length (`length_start`, or `length_retry` after a wait), and one at the end |
| `tries.tsv` | one row per try of a length: its place in the order, group, n, the try (0 first), the wait before it (`none`, `quiet` or `timeout`, its seconds and windows), its start in µs, and whether it was `timed`, `lost`, or `stopped` (exit 3 or 9, below) |
| `summary.tsv` | per size band the lengths, plans and missing plans; the logical batches still flagged after their re-runs, over every try of every length; whether more than 25% of the plans are missing; and that Stage B has no pass or fail. In a later part, the bands and the 25% count every part so far |

`cells.tsv` holds each plan's tree, so it is the fits' input on its own: the features of a plan
come from lowering its tree, as `fcp_prior` does for Stage A's plan cases.

**Exit codes** are `fcp_micro`'s:

| Exit | Meaning |
|---|---|
| 0 | every length ran |
| 1 | a sentinel batch stayed flagged in the preflight |
| 2 | a refusal before anything ran: the list, the run number, the build (a full run needs Release with `FCP_NATIVE`) or `--out` |
| 3 | `config.tsv` could not be written (nothing timed), or a length's blob could not be written (the run stopped there) |
| 5 | the reference guard failed in a full run |
| 6 | the preflight or QoS failed |
| 8 | `--out` missing, an output file already there, or one that cannot be created |
| 9 | a person stopped the run (§3, A run in parts): the lengths in `cells.tsv` are whole |

Exits 2, 6 and 8 time nothing and leave nothing behind.

## 5. The fits: `fcp_fit`

```
fcp_fit --cells CELLS_TSV --plans LIST --prior THETA --seed F --out-b2 FILE --out-b1fit FILE
```

For a run in parts, `--cells` is given once for each part's file, in order. `fcp_fit` then reads
the `config.tsv` and `tries.tsv` next to each, refuses files that are not the parts of one run, and
uses the lengths that each part finished (§3).

`fcp_fit` turns a Stage B run into B2_f and B1′-fit_f, as `docs/prereg.md` §5 defines them, by the
procedure of [fit.md](fit.md) §3. It times nothing.
- **The rows** are seed f's training plans, given as a plan list in the format above. Each must be
  in `cells.tsv` with the same tree. A plan that is missing or was not run is left out and listed.
- **Each row's features** come from lowering its tree, forward and out of place, with the feature
  constants in force. Its time is its T.
- **B2_f** is the fit with the Stage A prior θ0 (`fcp_prior`'s θ file), every coefficient free,
  the folds of 'FCPFIT0f' and the λ grid.
- **B1′-fit_f** is the same fit on the same rows, weights, folds and grid. Only the coefficients
  B1′-fit keeps are free, with their Stage A values as the prior; every other is 0.
- **Output.** Both θ files, which `fcp_explain` and the planners read, and a report: the plans
  used and left out, and for each fit λ, the cross-validation errors, the merges, the condition
  numbers, the error, and each coefficient with its prior, value and VIF.

It writes nothing if more than 25% of the seed's plans are left out. Exit codes: 0 written; 2 a
usage error, an input it cannot read or refuses, or an incomplete sample; 8 an output that exists
or cannot be written.

The tests plant times that are exactly θ0's prediction. Then θ0 has no error and no ridge cost, and
both fits must return it.

## 6. Not here

- **The sample.** `fcp_top16` writes the top 16 of fit.md §4 as a plan list in the format above
  ([planners/top-plans.md](planners/top-plans.md)), and `planner/random_plans.hpp` draws the
  random plans ([planners/random-plans.md](planners/random-plans.md)) and
  `planner/neighbours.hpp` the neighbours ([planners/neighbours.md](planners/neighbours.md)).
  `fcp_sample` writes each seed's list and their union ([planners/sample.md](planners/sample.md)).
  A seed's plan list and the union that
  `fcp_stageb` times are both plan lists in the format above.
- **Large plans.** Random plans can be large (up to 450 MB near 2^20, mostly tables). The
  duplicate check of §2 compares them by hash. While a length runs, each of its plans is a blob
  file that the batches read back, so a length with many such plans writes several GB (at 966056,
  18 random plans of about 400 MB each would be about 7 GB) and reads each back before every
  batch. The files go when the length ends.
- **The feature constants.** Stage A's bend points set T₁ and T₂ (`docs/fit.md` §2). These tools
  use `feature_params`' defaults, and `fcp_prior` writes θ0 only once a commit has made them the
  rule's values.

## 7. Run 1

Run 1 is `results/dev/stage-b-1`. The files are as `fcp_stageb` wrote them, with the log of the
script that waited for a quiet Mac (`wait-log.txt`). The binary was the Release build, with
`FCP_NATIVE`, of `36059b4`, and the list was `results/dev/stage-b-sample/union.tsv`: 10 130 plans
at the 160 train lengths.

The waiter launched it once the battery was full at 0 mA, the 15-minute load had stayed under 1.5
for 3 checks a minute apart, and two 30 s windows in a row had at most 0.5 of a core busy. It ran
from 2026-12-15 16:29:58 UTC to 2026-12-16 00:47:29 UTC (30 093 s) and exited 0. All battery
readings were 0 mA with the adapter connected, at about 30 °C and thermal level 0. The reference
guard read 4.4145 GHz.

**2 784 of the 10 130 plans were timed and 7 346 are missing (73%)**, so `summary.tsv` says
`incomplete 1`. `fcp_fit` refuses every seed: 70.8% of each seed's 5 120 plans are missing, over
its limit of 25%. 28 906 of the 78 060 logical batches were still flagged after their re-runs.
The re-runs are why the run took 8.4 hours, not the 4 of §3. Two causes account for nearly all of
it.

**Host load (flag 4) lost 93 lengths whole.** At each of them, the four tries of one round were all
flagged, so every plan of the length is missing. 87 were flagged for host load alone, and 86 of the
93 failed in round 0. They came in two spells. Of the lengths that started 2.0 to 3.0 hours into
the run, 40 of 43 were lost; of those that started 4.0 to 5.5 hours in, 43 of 44. Outside those
spells, 10 of 73 were lost. The spells were about 05:30 to 06:30 and 07:30 to 09:00 local time,
with the display off. Something else on the Mac used more than half a core then. The power log
shows only routine background services, so what it was is not known.

**The clock (flag 2) put most large plans out.** The clock that each batch measured was either at
the reference or about 8% under it, at 0.916 to 0.921 of it, with little between. Which of the two
depends on the plan:
- 3 673 plans measured under it in every round, 5 918 in none and 540 in some;
- the plans under it are mostly at large lengths and at lengths with large prime factors, the
  plans with the most memory traffic;
- flag 2's 2% therefore makes them missing, so only 22 plans above N = 65 536 were timed, and none
  above N = 165 888.

The temperature, the thermal level and the battery stayed where they were, so this is not
throttling: the chip runs these plans at a lower clock, in every round. The opening sentinel was
more than 2% under the reference in 80 of the 1 213 rounds, probably after such a plan, and in 42 of
them it stayed there through its three retries. In 10 other rounds its time was more than 6% off
(flag 6). Stage A's 25 cases missing for the clock, its largest working sets at 2.0% to 6.2% under
(`docs/stage-a.md`, Run 1), look like the same effect.

Run 1 cannot be fitted, and a second run under the same rules would again lose every large plan.
§8 sets out what changed for run 2.

## 8. The clock limits from 16 Dec

`docs/prereg.md` §3 lets the harness at `model-v1` replace flag 2's 2% and flag 6's 3% "using train
sessions only". Deviation 4 had already used that clause to move flag 6 to 6%, and left flag 2 at
2% (`docs/prereg-deviations.md` §4). On 16 Dec, after run 1, the author set **both to 10%**:
`thresholds` in `bench/harness.hpp`, which every harness tool reads. Run 1 is a train session, so
this stays within the clause, as deviation 4's change did, and needs no entry.

- **Why 10%.** The P-core clock has two levels, 4.415 and 4.043 GHz (deviation 4, "Why"). In run 1,
  the batches under the reference were mostly at 0.916 to 0.921 of it, about 8% under, and 99% of
  them above 0.915. 10% keeps that level and still flags a batch further off. Under it, 356 of run
  1's 167 091 batch tries (0.2%) would have carried flag 2, against 117 925 (70.6%) under 2%. A
  batch that ran partly on an E-core carries flag 1 whatever its clock.
- **What it means for T.** Deviation 4's spin holds most plans at the upper level. The plans with
  the most memory traffic ran at the lower one in every round of run 1, so from run 2 on their T is
  measured there, which is the clock they get in use. A plan whose batches fall at both levels
  has its T, the median over rounds, from both.
- **Where it holds.** Every timing run from now on reads the new values, and each start record
  prints them: Stage B's run 2, the vDSP rule's session, the held-out runs. Runs already made keep
  the values they printed. The tests of `fcp_clockdiag`, `fcp_clockdiag2` and `fcp_context`, whose
  sessions are done, pin 2% and 6%, the values they were written for. The harness's tests use
  10%, and check that a batch at 0.916 of the reference is not flagged.
- **What is unchanged.** Flag 4 and its h of 0.5 cores, which lost run 1's 93 lengths, stay as
  they are: that load came from outside the run.

## 9. Run 2

Run 2 is `results/dev/stage-b-2`. The files are as `fcp_stageb` wrote them, with the log of the
script that waited for a quiet Mac (`wait-log.txt`). The binary was the Release build, with
`FCP_NATIVE`, of `a843853`, which holds §8's limits; the list was run 1's, and the seed
`'FCPSTGB2'` (`--run 2`). `fcp_stageb` has not changed since.

The waiter's checks were run 1's. It launched the run at 03:35 local time on 18 Dec 2026. The run
went from 2026-12-17 16:39:59 UTC to 21:27:35 UTC (17 498 s) and exited 0. The battery read 0 mA
with the adapter connected (14 mA twice), at 29.8 to 30.9 °C and thermal level 0. The reference
guard read 4.4147 GHz.

**3 882 of the 10 130 plans were timed and 6 248 are missing (62%)**, so `summary.tsv` again says
`incomplete 1`, and `fcp_fit` refuses every seed: 61.4% of each seed's 5 120 plans are missing.
§8's limits did what they were for: 1 103 of the 72 015 logical batches were still flagged after
their re-runs, against 28 906 of 78 060 in run 1, and flag 2 marked 477 of the 77 993 batch tries.

**Host load (flag 4) lost 97 lengths whole**, 6 125 of the missing plans; 95 of them failed in
round 0. Of the lengths that started in the run's first 1.5 hours, none was lost. From 1.5 to 3.0
hours in, 24 of 35 were lost; from 3.0 to 3.5 hours, 1 of 18; from 3.5 hours to the end, 72 of
76. Most host-load flags fell from about 06:00 to 06:20 and from 07:20 to the run's end at 08:27,
local time.

**What it was.** macOS's scheduler of background tasks (`dasd`) logs each task it starts and
completes. Two Spotlight tasks match the spells, in both runs, and nothing else ran for more than
3 minutes then except a storage task (`nand_task_scheduler`, 07:31 to 08:13 in run 2):

| Task (local time) | Run 1, 16 Dec | Run 2, 18 Dec |
|---|---|---|
| `com.apple.corespotlight.knowledge` | 05:20 to 06:23 | 05:20 to 06:23 |
| `com.apple.corespotlight.knowledge.inference` | 07:22 to 08:58 | 07:22 to 08:28 |

Run 2's second task completed a minute after the run ended. Run 1's spells (§7: about 05:30 to
06:30 and 07:30 to 09:00) are the same tasks. macOS starts such tasks when the Mac is idle on
power, and these two started at the same minutes on both mornings. While they ran, the rest of the
Mac used more than flag 4's 0.5 of a core.

**The rest.** 123 plans at 8 lengths from N = 144 949 up are missing. Each had a round whose four
tries were all flagged, every one for flag 3 (a context switch in a batch, with c = 0), some with
flag 2 or 5 as well. At these lengths a batch's calls take long enough to meet a switch.

Run 2 cannot be fitted either. A run that ends before about 05:15 would miss both tasks: run 2's
first 1.5 hours, before them, lost no length.

## 10. Timing a lost length again

After run 2 the author chose, on 18 Dec, that `fcp_stageb` should wait out host load rather than
have each run start at a time picked to miss Spotlight's tasks. §3 has the rule; this is why it
looks as it does.

- **Why.** Runs 1 and 2 lost 93 and 97 lengths whole, nearly all to host load in round 0, during
  two tasks that macOS starts at about 05:20 and 07:20 (§9). Outside those spells, run 2 lost no
  length in its first 1.5 hours. Leaving the run waiting is cheaper than choosing when to start
  it, and it does not touch Spotlight or any other setting of the Mac, which stay the author's.
- **What it waits for.** The quiet a round needs, measured the same way: flag 4's 0.5 of a core.
  The windows are 30 s, as were the waiter's for runs 1 and 2: each holds 3 000 of the counters'
  10 ms ticks per core. Ten in a row, 5 minutes, so that a lull inside a task does not end the
  wait.
- **The limits.** 3 hours per wait is longer than the longest task seen (07:22 to 08:58 in run 1).
  8 hours in all bounds how long a Mac that is never quiet can hold a run. Three tries: a length
  lost to a lull costs about a minute, so a third try is cheap.
- **What it keeps.** Each try is §3's procedure as it was, with all its flags and re-runs, and the
  probes start again. The order of the lengths is fixed before any is timed, and a try draws from
  the session's generator, so a run with tries differs from one without only after the first
  wait. Only lengths lost whole are tried again. Only the last try's cells count, so no plan's
  times mix two tries.
- **Whether the quiet lasts.** In run 3, four of the five tries that followed a quiet wait were
  timed, and one was lost again (§12).

## 11. Run 3's first part, and timing a run in parts

Run 3 is the first under §10's rule. Its first part is `results/dev/stage-b-3`. The waiter was
started at 01:39 local time on 19 Dec 2026, and the battery was full at 02:34. The author stopped
the run at about 09:48 to use the Mac, with 23 of the 160 lengths timed: 1 407 of their 1 444
plans, in 1.2 hours of timing. The author chose the same day to keep them, rather than time all 160
again in one session.

**Why so little.** `fcp_stageb` refused to start 18 times between 02:37 and 08:33. Each time the
waiter had read a 15-minute load of 1.41 to 1.48, under the limit of 1.5, and started the tool. The
tool then checked its 10 130 plans, about four minutes of one core, and only after that read the
load for its preflight. Each refusal left no file, and its message was not kept, so this cause is
inferred: a Mac at 1.4 goes over 1.5 after four minutes of one busy core. The start that passed,
from 1.43, read 1.49. From 19 Dec the preflight judges the load as the tool started (§3), and
`fcp_slot` does the same ([slot.md](slot.md) §3). The limit has not changed.

**Why parts.** A whole run takes about 8 hours and needs the Mac to itself. The author uses the Mac
by day, and chose on 19 Dec that a stopped run carries on another night instead of starting again.
- **What stays the same.** A length's plans are compared with each other, so each length is timed
  whole in one part, under the rules of §3. The fits were already reading lengths timed hours apart.
- **What differs.** The lengths after a stop are in a new random order, and each part has its own
  reference frequency and sentinel.
- **The binary.** `fcp_stageb` had to be rebuilt after the first part to gain `--continue`. In a
  build of this change the kernels' code has the sizes it had before, but their addresses moved by
  28 to 112 bytes modulo 128. A plan's time can depend on that. It would be a difference between run
  3's first 23 lengths and its other 137, not between two plans of one length. The fits' errors
  show none (§12). The first part's binary has the SHA-256 that begins `ccc3d7b82c99`.

## 12. Run 3, complete

Run 3 is `results/dev/stage-b-3` (§11) and `results/dev/stage-b-3-part-2`. The files are as
`fcp_stageb` wrote them. The second directory also has the waiter's log of both nights
(`wait-log.txt`). The second part's binary was the Release build, with `FCP_NATIVE`, of `afdd932`;
its SHA-256 begins `c2ae4c99a663`.

The waiter was started again at 23:15 local time on 19 Dec 2026 and launched the second part at
00:22. The part ended at 2026-12-19 21:24:58 UTC, after 28 926 s, of which 9 093 s were waits, and
exited 0. It timed the 137 lengths that were left. The reference guard read 4.4143 GHz. The battery
was in condition at 141 of its 142 reads. The other, before N = 42 337, read −241 mA as the adapter
went from 35 W to 17 W.

**9 947 of the 10 130 plans were timed and 183 are missing (1.8%)**, so `summary.tsv` says
`incomplete 0`. No length was lost.

**The missing plans** are at 12 lengths from N = 211 681 up. 179 of them had a round whose four
tries all carried flag 3, a context switch, as at these lengths in run 2 (§9). The other four had
mixes of flags 2, 3 and 5.

| At those 12 lengths | Plans | Missing |
|---|---|---|
| top plans | 192 | 1 |
| neighbours | 360 | 15 |
| random plans | 216 | 167 |

They are the slow ones: B2_1 predicts a median of 311 ms for a missing plan and 32 ms for a timed
one. So at these lengths the fits rest on the top plans, the neighbours and the fastest of the
random plans.

**Lengths timed again.** Host load (flag 4) lost four lengths, and §10's rule recovered all four:

| N | Part | Tries | Waits |
|---|---|---|---|
| 518 616 | 1 | 2 | 330 s |
| 2 016 | 2 | 2 | 840 s |
| 804 | 2 | 2 | 300 s |
| 720 | 2 | 3 | 2 011 s, then 5 942 s |

Every wait ended quiet. N = 720's second try was lost all the same, so 5 quiet minutes do not
always mean that the next try stays quiet. What loaded the Mac was not looked up.

**The two parts.** The mean over lengths of ln(B2_1's prediction / T) is −0.017 for the first
part's 23 lengths and −0.013 for the other 137. The difference is −0.4%, with a standard error of
1.1%, so the rebuilt binary (§11) made no difference that shows here. One under about 2% would not
show.

The six fits are in [fit.md](fit.md) §6.
