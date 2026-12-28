# The slot runner

Status: **the first and third pieces of PR E of M4**. `fcp_slot` runs one attempt at a timing
slot of `docs/prereg.md` §3: S1 to S3, E1 to E3 or T1 to T3. It times every candidate of every
length of a plan list in 31 shuffled rounds, writes the attempt's ledger, and computes void rules
(b) and (c). It also runs one part of E0 or T0 (§9), which plans one length with B3m and B4
through the in-context timer, checks their plans against §4, and times every planner's planning.

It runs in **rehearsal mode**, where every length must be a train length (§2, Rehearsals), and in
**eval mode** ([eval.md](eval.md) §6), on test lengths. The launcher, `fcp_launch`
([launch.md](launch.md)), runs its attempts: it pushes each start record before the timing starts.
Only the launcher starts eval mode, and only once the tag `model-v1` is on GitHub, where it has been
since 26 Dec 2026 (UTC). This page describes rehearsals; where eval mode differs, it says so or
points to eval.md.

- Code: `bench/slot.hpp`, `bench/slot.cpp`, the tool `bench/slot_main.cpp`, and
  `bench/digest.hpp` (SHA-256 through CommonCrypto). E0's and T0's parts (§9): `bench/part.hpp`
  and `bench/part.cpp`. The list maker `fcp_slotlist` (§8): `bench/slot_list.hpp`,
  `bench/slot_list.cpp` and `bench/slotlist_main.cpp`.
- Tests: `tests/slot_test.cpp` and `tests/slot_list_test.cpp` (`fcp_slot_tests`). They run the
  driver and the parts on a fake clock, plan with made-up θ, and time nothing. One part's test
  runs §4's check for real, untimed, at a small train length. No test runs `fcp_slot`.

## 1. The command

```
fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR [--max-load15 X]
fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE --out DIR
```

E0's and T0's parts take another command (§9), and eval mode's is the launcher's
([eval.md](eval.md) §6).

- `--slot` is S1 to S3, E1 to E3 or T1 to T3. The slot fixes the build (§3, Seeds and builds:
  build 2 for S2, E2 and T2). The binary refuses a slot of the other build (§10).
- `--attempt K` (1 to 999) sets the seed: SplitMix64 from `0x4643505345535331` ('FCPSESS1') plus
  K. The seed orders the lengths, shuffles the rounds and draws the buffer offsets.
- `--out` must be an existing, empty directory. A rehearsal may not write under `results/raw/`,
  which holds slot attempts only. A smoke run may not write under `results/` at all.
- A full run needs a Release build with `FCP_NATIVE` on. `--smoke` runs three rounds, from any
  build, and its (b) and (c) are not judged.
- The launcher adds options of its own ([launch.md](launch.md) §3):
  - `--commit` (the commit it runs from) and `--launcher-sha256` go into the start record;
  - `--handshake` makes the run wait after its start record for the launcher's push (step 5 of
    §4);
  - `--heartbeat-fd 3` names the pipe its watchdog listens on. After a ledger line, at most once a
    second, the run writes one byte there, without blocking, so the watchdog hears that batches
    still end. While it waits for a quiet Mac (deviation 13) no batch ends, and it writes one after
    each 30 s window instead. The commands it runs (`pmset`, `sysctl`) do not inherit the pipe.
    `--watchdog-s` gives the watchdog's time, for the start record only.

## 2. The plan list

The list is tab-separated, with `#` comment lines allowed. Its header is `n role tree sha256`, with
one line per (n, role). This is §3's plan-list form: each plan's tree, and the SHA-256 of its blob,
which the tool rebuilds and checks.
- **role:** a planner as `docs/outcomes.md` names them (`b0`, `b1`, `b1prime`, `b1fit_1..3`,
  `b2_1..3`, `b2minus`, `b3m`, `b4`), an audit plan (`audit_00` to `audit_63`), `vdsp`, or one of
  the null control's `copy_1..3` ([gate.md](gate.md) §6).
- **tree:** the canonical text (`planner::to_text`). vDSP's line has `vdsp:dft` or `vdsp:fft`
  instead: its entry point at n.
- **sha256:** of the tree's blob, lowered forward and out of place as Stage B lowers plans. vDSP's
  line has `-`.

Before anything runs, the tool refuses the list unless all of these hold:
- every n is a train length; in eval mode, a test length of the slot's set, with every length of it
  listed in full ([eval.md](eval.md) §6);
- every (n, role) appears once;
- an S slot names only `b1fit_1..3` and `b2_1..3`;
- a list with a `copy_f` is the null control's: a rehearsal of S1 in which every length has
  `b2_1..3` and `copy_1..3` and nothing else, each `copy_f` with `b2_f`'s plan;
- a vDSP line is not in an S slot, and vDSP takes its entry point at n;
- every other tree is one of n, lowers, and its blob's SHA-256 is the listed one.

The start record names the list by the SHA-256 of the bytes the tool parsed, not of the file read a
second time. `fcp_slotlist` (§8) makes lists.

## 3. Candidates

At each length, plans with the same bytes share one candidate, keyed by their SHA-256 (§3,
Candidates). vDSP's candidate is keyed `vdsp`. When `b2_1` is listed, the **twin** is added: a
second copy of B2_1's plan, keyed `twin`, with its own buffers at its own offsets. The null
control's `copy_f` is keyed by its role, so it is never shared: it has its own file, buffers and
probe, as B1′-fit_f has in a slot. The candidates of a length run in ascending key order, then the
twin. The order of the rounds is shuffled, but the order of the probes and of the rng's draws
follows this order.

B2_1's candidate is probed first, and the twin takes its m (§3, Unit). Every other candidate is
probed by `run_length`, before round 1.

## 4. An attempt, step by step

1. **Refusals of exit 2**, before anything is created and before any system check (only
   `--out`'s resolved path is read):
   - rehearsal mode;
   - the list;
   - the sentinel is a train length;
   - the attempt number;
   - the slot's build;
   - a Release build with `FCP_NATIVE`;
   - `--out` and the path it resolves to.
2. **Then:**
   - the empty output directory (exit 8 if it is missing or not empty);
   - the system preflight, printed with its UTC time: `docs/plan.md` §4's checks, the battery's
     idle gate, the 15-minute load average below `--max-load15`, and the bench lock. The load
     is the one read as the tool started, before its own check of the list's plans raised it
     ([stage-b.md](stage-b.md) §11);
   - `QOS_CLASS_USER_INTERACTIVE`;
   - the power assertion (`IOPMAssertionCreateWithName`, held until the process exits; §3, Void).

   If the preflight, the QoS class or the assertion fails, the exit is 6 and nothing is created.
   That failed preflight's log is the tool's output, with its time, which the launcher keeps in the
   attempt's directory ([launch.md](launch.md) §3; §3, Attempts: "logged with its time and
   output").
3. **The sentinel's reference:** the sentinel's blob written, a 0.3 s spin, the sentinel's 31
   preflight batches, then deviation 4's guard (the reference frequency within 1% of 4.415 GHz),
   in `fcp_aa`'s order. These are part of the preflight. Its output and time go to
   `preflight.tsv` whether it passes or not. A failed preflight starts no attempt: there is no
   start record, and nothing is timed (exit 1 or 5; exit 3 if the sentinel's blob cannot be
   written).
4. **The start record**, `start.tsv`, is written whole and closed (exit 3 if it cannot be). It
   holds:
   - the attempt, slot, build and mode;
   - the binary's path and SHA-256;
   - the list's path and SHA-256;
   - every value in force (thresholds, pauses, seed, battery rules, deviation 5), and the void
     rules' shares;
   - the preflight's output;
   - the Mac's model, macOS version and build.

   It also holds the commit and the launcher's SHA-256, which the launcher passes in, whether
   the run waits for the push, the heartbeat's descriptor and the watchdog's time, and the run's
   pid and its parent's (rule (d)'s check of a lost launcher reads them). Without a launcher, the
   first two are `NA (no launcher)`; a launcher's smoke, which reads no git, has the SHA-256 and
   `NA (smoke: no git)` for the commit.
5. **Before timing**, with `--handshake`: the run prints `slot::kStartReadyLine` and waits for one
   line on its stdin. The launcher pushes the start record, then replies `pushed`
   ([launch.md](launch.md) §3). Any other reply, or none, stops the run before any timing
   (exit 4).
6. **Per length, in the seed's order:**
   - a battery read (deviation 5);
   - the length's blobs written to files (§3, Memory);
   - B2_1's probe;
   - `run_length` with 31 rounds, which runs the opening sentinel, the shuffled candidates, the
     re-runs and the flags as Stage B and the A/A runs do;
   - the length's rows.

   Two deviations from §3 apply here:
   - **A candidate that has gone missing is not timed again** (deviation 12). Once a kept round
     leaves it flagged after its re-runs, its cell is missing, and it leaves the rounds that
     follow. If every candidate has, the length ends.
   - **A length lost whole is timed again once the Mac is quiet** (deviation 13): `fcp_stageb`'s
     rule and limits ([stage-b.md](stage-b.md) §3, `bench/quiet.hpp`). The length's blobs and
     ledger files stay in place between its tries. Each try probes again, B2_1 first, and times
     every candidate afresh, those stopped in the lost try included.

   Smoke keeps the first rule and times each length once. E0's and T0's parts (§9) have no rounds,
   so neither rule touches them.

   A blob that cannot be written, or a B2_1 whose probe finds no m (§7, reading 7), stops the
   attempt there (exit 3).
7. **At the end:**
   - the final battery read;
   - deviation 5's battery report, which goes into `end.tsv`, never to stdout;
   - (b) and (c), into `void.tsv`.

**Blind (§3).** While it runs, the tool prints progress and flag counts only: each length's
position, n, candidates, missing cells and re-runs, and each wait for a quiet Mac with its
length. It prints no time of a batch, ratio or battery read. The
sentinel's reference frequency is preflight output, which the start record holds anyway.

## 5. The output

| File | What |
|---|---|
| `preflight.tsv` | the preflight's time and checks, the sentinel's m, ns and reference frequency, and the guard |
| `start.tsv` | the start record (§4 step 4) |
| `ledger-<n>-<part>.tsv` | every batch of length n, probes and sentinels included, in `fcp_stageb`'s columns. A new part starts before a file would reach 50 000 000 bytes, so each is below 50 MB (§3, Ledger) |
| `power.tsv` | the preflight's battery read, one before each try of a length (`length_start`, then `length_retry`), those during an E0 or T0 part (`during`, §9), and the final one (deviation 5) |
| `cells.tsv` | one row per candidate of each length that ran: n, key, the roles it stands for, m, T, rounds kept, missing |
| `times.tsv` | `docs/outcomes.md` §1's times table: n, session (the slot), key, t01 to t31. `fcp_outcomes` reads E and T sessions only; an S slot's is for the ledger reader |
| `gate-times.tsv` | S slots: `docs/gate.md` §1's table, T of the six gate roles and the twin, `NA` where missing or not listed |
| `tries.tsv` | one row per try of a length, in `fcp_stageb`'s columns: the wait before it, its start, and whether it was timed, lost or stopped. A try's ledger rows are those from its start to the next try's |
| `waits.tsv` | one row per 30 s window of each wait: its host load, and how many quiet windows in a row it makes. Written as each window ends, so that the attempt's files change during a wait, which rule (d)'s check of a restart goes by ([launch.md](launch.md) §3) |
| `void.tsv` | (b) and (c), with their counts, per band; and (b) and (c) as §3 is written (below) |
| `end.tsv` | the order of the lengths, how many were begun and how many done, the re-runs, the lengths timed again, the waits and their time, the end time, the wall time, the seconds the Mac slept since the opening (`slept_s`, which no other time counts), the exit, the process's peak memory (`peak_rss_bytes`), the largest ledger file (`largest_ledger_bytes`), and the battery report. §2 asks each rehearsal for the last two |

**Void rules (§3).**
- (b) is the share of logical batches still flagged after their re-runs: one per round try and
  candidate, the sentinel included (deviation 4). It holds above 10%.
- (c) is the share of the list's lengths that are missing. For an S slot, "missing" means missing
  for the gate: a listed `b1fit_f` or `b2_f`, or the twin, is missing. For other slots it means
  missing for G: `b1fit_1`, `b2_1` or the twin. It holds above 10% overall, or above 25% of one
  size band's lengths.
- Exactly 10% (or 25%) does not hold.
- (b) counts the batches that ran, those of a lost try included. (c) goes by each length's last
  try.
- **As §3 is written**, without deviations 12 and 13, both go by each length's first try alone, in
  the `written_` lines. They decide nothing.
  - `written_void_c` counts a length whose first try was lost as missing.
  - `written_void_b` is `unknown` when it depends on the batches deviation 12 left out: 10% lies
    between the share if all of them had passed and the share if none had.
- Neither is judged for an attempt that stopped before its end, or for a smoke run. Rule (d), and
  whether a stop counts as void, is the launcher's to record.

## 6. What the model freeze fixed

- Both builds' SHA-256 are in `results/prereg/builds.tsv` since step 3 of the model freeze
  ([freeze.md](freeze.md) §4).
- The watchdog's time is in `results/prereg/eval-args.tsv` since step 1. The watchdog itself is the
  launcher's ([launch.md](launch.md) §3): no batch ending within that time, a part that hangs inside
  one call among them (§9, reading 5).

## 7. Readings

Settled on 19 Dec 2026, by the review that [outcomes.md](outcomes.md) §9 describes. All seven stay
as they were.

1. **"Below 50 MB"** is read as below 50 000 000 bytes, the smaller of the two readings.
2. **A planner with no line at n** (no plan, or a failed accuracy check) is never timed, and does
   not make n missing for (c). Only listed cells that went missing in timing count. A length
   without `b2_1` has no twin.
3. **The sentinel's reference is part of the preflight**, before the start record, as §3 lists
   the start record's "preflight output". `fcp_stageb` wrote its record before the sentinel's
   batches. A failed sentinel preflight, or a failed reference guard, starts no attempt.
4. **The output directory must be empty**, rather than only free of the tool's own file names, so
   no file of another run can sit beside an attempt's ledger.
5. **The battery report** goes into `end.tsv`, not to stdout. Deviation 5's report lists reads
   with the lengths they came before, and the blind rule holds until the ledger is pushed.
6. **A rehearsal's attempt number** seeds as a slot attempt's does. Its numbering is the
   launcher's.
7. **A B2_1 whose probe finds no m** stops the attempt, on the tool's own error (rule (d)),
   since the twin must take B2_1's m. Only a plan that never reaches 100 µs in 64 doublings does
   this.

**Checked in the first smoke (17 Dec 2026).** The power assertion is new to the timing path:
`fcp_aa` and `fcp_stageb` never held one. If it left a thread in the process, that thread's wakes
inside a batch would show as flags 1 and 3. `power.tsv`'s `threads` column was 2 in all six rows,
as in every session since deviation 5: the assertion adds no thread.

**Checked in a smoke of deviation 12 (18 Dec 2026).** Two train lengths, three rounds each, on
battery and with the Mac busy (1-minute load 18 at the preflight).
- At n = 555179, 21 of 27 candidates were still flagged after round 1's re-runs, every one of them
  for context switches. Rounds 2 and 3 timed the other 6 alone, and `batches_not_run` was 42.
- No length was lost whole, so deviation 13's retry did not run. It first ran on the Mac in S1's
  rehearsal on 21 Dec, at four lengths ([rehearsals.md](rehearsals.md) §6).
- `fcp_read --check` worked the attempt out again from its ledger and agreed with every file.

## 8. Making a list: `fcp_slotlist`

`fcp_slotlist` plans every length of a slot with every planner the slot times, and writes the
slot's list (§2). It plans and lowers; it times nothing, so it may run at any load. It is the
planning half of the launcher's preflight step (`docs/prereg.md` §2, the model freeze: "the chosen
plan of every model-v1 planner, and every audit plan"). The other half is the check against
`accuracy-model-v1.tsv` ([accuracy.md](accuracy.md) §5).

```
fcp_slotlist --slot SLOT --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
             [--b2_1 THETA] [--b2_2 THETA] [--b2_3 THETA]
             [--b1fit_1 THETA] [--b1fit_2 THETA] [--b1fit_3 THETA]
             [--vdsp none|dft|fft-else-dft] [--audit K] [--partial]
fcp_slotlist --null-control --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
             --b2_1 THETA --b2_2 THETA --b2_3 THETA
fcp_slotlist --for-accuracy --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
             --b2_1 THETA ... --b1fit_3 THETA
fcp_slotlist --eval (--for-accuracy | --slot SLOT [--choices FILE]) --out FILE
```

- **`--eval`** makes the model freeze's files, on the test lengths ([freeze.md](freeze.md)). It
  takes the θ, the lengths, the vDSP rule and the accuracy file from step 1's commit, and refuses
  until that commit is on GitHub's `main`. Its slot lists leave out the plans that failed the
  accuracy check.
- **`--choices`** adds B3m's and B4's lines to an E or T slot's list, from `fcp_read`'s
  `choices.tsv`.
- **`--null-control`** writes the null control's list ([gate.md](gate.md) §6): `b2_1..3`, then the
  same three lines as `copy_1..3`.
- **`--for-accuracy`** writes `fcp_accuracy`'s input in place of a slot's list: at each length the
  ten planners' trees and the 64 audit places, a place with no plan among them
  ([accuracy.md](accuracy.md) §5).
- **Lengths:** without `--eval`, every one must be a train length, checked before any planner runs:
  no fitted planner (B2, B2⁻, B1′-fit, Stage A's prior) runs on a test length before step 1 of §2.
  `--lengths` reads one per line, with `#` comments.
- **What it lists**, per length, in this order:

  | Slot | Lines |
  |---|---|
  | S1 to S3 | `b1fit_1..3`, `b2_1..3` (`fcp_slot` adds the twin) |
  | E1 to E3, T1 to T3 | `b0`, `b1`, `b1prime`, `b1fit_1..3`, `b2_1..3`, `b2minus`, `audit_00` to `audit_63`, `vdsp` |

  `b2minus` is B2⁻ with B2_1's θ. `fcp_fit` writes each θ file (`--out-b2`, `--out-b1fit`). The
  audit places are `fcp_audit`'s sample: SplitMix64 restarted at `kAuditSeed` for each length.
  B3m's and B4's lines come from E0 and T0, which plan by timing: `--choices` adds them last.
- **A full list** needs all six θ and, in an E or T slot, all 64 audit places and a `--vdsp` rule.
  `--partial` lifts those three, for smoke runs and tests; its list says so in its first line.
- **vDSP's entry point:** `--vdsp` says which: `dft` takes the DFT routine wherever vDSP has it, and
  `fft-else-dft` takes the FFT routine at the powers of two, else the DFT routine. `model-v1` fixed
  `dft` for the slots, from train timings ([vdsp.md](vdsp.md) §4).
- **A planner or audit plan with no plan at n** (it throws `unlowerable`) gets no line there, and a
  `# note:` line says so. `fcp_slot` then has no candidate for that role (§7, reading 2).
- **Checks before writing:**
  - every planner's tree, as text and read back, lowers to the bytes of the planner's own plan;
  - the text reads back as the same lines;
  - `fcp_slot`'s own check (§2) accepts it.

  Then the list is written to `--out`, which must not exist.
- **Comments:** the list's first lines name the slot, the audit places, the vDSP rule, each θ file
  by path (home shown as `~`) and SHA-256, and the notes. There is no date in a list, so the same
  inputs give the same bytes.
- **Exit status:** 0 written; 1 a planner failed, or the list made fails a check (a bug); 2 a usage
  error, a refusal or an unreadable input; 3 the list cannot be written.

## 9. E0's and T0's parts

`docs/prereg.md` §3 runs E0 (T0) in parts, one length each, in ascending N; each part is an attempt
with its own start record. `fcp_slot --slot E0` (or `T0`) runs one part. The launcher runs a
slot's parts one after another and pushes each ([launch.md](launch.md) §4).

```
fcp_slot --rehearsal --slot E0 --attempt K --n N --estimate THETA0 --out DIR
         [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA] [--vdsp none|dft|fft-else-dft]
         [--partial] [--following-part] [--time-limit-s S] [--max-load15 X] [--smoke]
```

- **`--n`** must be a train length of at most 2^20: before `model-v1`, B3m and B4 plan train
  lengths only, in rehearsal mode (§2). Eval mode takes a test-A length for E0 and a test-B length
  for T0, and times every plan ([eval.md](eval.md) §6). E0 and T0 run build 1. A part takes no
  list. The part's own refusals (the length, the θ files given) come before any θ file is read.
- **θ files:** `--b2_f` and `--b1fit_f` are the fitted planners' θ, as `fcp_slotlist` reads them.
  `--estimate` is θ0 (`results/dev/stage-a-prior/theta0.txt`), whose prediction gives a rehearsed
  plan its calls per batch (`docs/planners/b3m.md` §9). A full part needs all six fitted θ and a
  `--vdsp` rule; `--partial` leaves them out, for smoke runs and tests. The start record names each
  file, with the SHA-256 of the bytes the tool read.
- **`--following-part`** marks a part after the first of one launcher run. Its preflight reads the
  load average but does not check it (§3, Slots: only the first part of such a run checks it), and
  `preflight.tsv` says "not checked".
- **`--time-limit-s S`** is the part's limit, optional in a rehearsal. `model-v1` fixed it for the
  slots at 172800 s, from E0's rehearsal ([rehearsals.md](rehearsals.md) §7). A part past it stops,
  void under (d), with exit 7.

**What a part does**, after §4's opening (refusals, the system preflight, the sentinel's
reference, the start record):
1. A battery read.
2. **Every planner's planning of n** (§3, Slots: E0 "times every planner's planning"): B0, B1, B1′,
   each B1′-fit_f and B2_f given, and B2⁻, in the list's order (§8), then vDSP's setup. Each is
   called once untimed, then three times timed. The three must give the same bytes as the first.
3. **B3m, then B4, through one in-context timer** (`bench/in_context.hpp`). B3m runs with its trees
   whole timed as pieces. B4 then runs with trees whole timed as plans, with deviation 4's spins.
   B4 shares the pieces B3m timed: each piece is timed once per part (entry 9).
4. **§4's checks**, untimed, as `fcp_accuracy` runs them (`tests/plan_accuracy.hpp`). First B3m's
   choice: if it fails, B3m has no plan at n (§5). Then B4's timed plans in time order until one
   passes. That plan is B4's choice (§5: "its fastest timed plan that passes §4, checked in E0
   (T0) in order of time").
5. A final battery read.

**The battery during a part.** A part can run for most of a day at one length, so the reads before
its length and at its end say little of the hours between. It therefore also reads the battery once
60 s have passed since its last read, at the next point where it checks its time limit: after a
planner's call, a ledger line, a window of entry 16's waits, or a check. No read falls inside a
timing. Each is a row of `power.tsv` (`during`), written at once. In the battery report, reads out
of condition one after another are one line: from when to when, how many, and the range of their
currents. The report voids nothing.

**Its output:** `preflight.tsv`, `start.tsv`, `power.tsv`, `void.tsv` and `end.tsv` as in §5,
and:

| File | What |
|---|---|
| `planning.tsv` | per planner: n, role, the plan's SHA-256, the median and the three timed calls in ns, the spins in them, the ms of entry 16's waits in them, and a note (no plan, or vDSP's entry point). Then three rows of one timed run each: `b3m`, `b4_own` (B4 after B3m, sharing its pieces) and `b4` (the two together). `b4_own` and `b4` carry the SHA-256 of B4's choice |
| `checks.tsv` | §4's check of B3m's choice (rank 0) and of B4's plans in time order: SHA-256, L, the bound, the largest error and the verdict |
| `plans.tsv` | B3m's and B4's choices that passed §4, as a plan list (roles `b3m` and `b4`), which `fcp_slot` reads: for E1's (T1's) list |
| `ledger-<n>-<part>.tsv` | the in-context timer's ledger, one line per piece or tree it ran, and from entry 16 one per timing, with its host load, the wait before it and whether it counts (`in_context::ledger_header`), below 50 MB a file |

A part's `void.tsv` holds (d) alone: whether the part stopped on an error or at its time limit,
and why. A part whose opening stopped after its files were made (exit 1, 3, 4 or 5 before the
start record's push) says "no attempt started" there, with the reason: it is not an attempt.
Its `end.tsv` holds n, whether the attempt started and whether every step ran, why it stopped,
the counts (planners, B3m's pieces, B4's timed plans and checks, the rank of B4's choice, the pieces
and trees with no time in each of the two, B4's choices with no plan, ledger lines, timed and
rehearsed plans, spins, batch re-runs, and entry 16's timings again, waits, their ms and those
that reached the limit), the end time, the wall time, the seconds the Mac slept (`slept_s`), the
exit, the peak memory, the largest ledger file and the battery report. A part that stopped keeps the
rows of the steps it finished, and its timer's counts.

**Blind (§3).** stdout says progress counts only: the planners planned, B3m's pieces, B4's timed
plans, the plans checked, and whether B4 has a choice. It says no time.

**Exit codes:** §4's codes, and also:
- 3 when a planner, B3m, B4 or a check throws: the part stops there, void under (d);
- 7 past the time limit: void under (d).

§3: a part is void only under (d), and has at most 3 attempts per length.

**E0's rehearsal** (§2) runs one part on each of the three largest train lengths of
`prime_smooth`, `prime_rough` and `large_pf`, with no time limit. Each `end.tsv` gives the part's
duration, peak memory and largest ledger file. The longest part sets the time limit.

**Readings for the author.** Agreed by the author on 17 Dec 2026, as written here.
1. **A planner's planning time** is the median of three timed calls after an untimed one, each from
   the call to its plan's bytes (`format::serialize`). One call would sit at the clock's noise for
   small N, and a first call pays for cold caches. vDSP's planning is its setup
   (`vdsp::transform`, made and freed).
2. **B4's planning time** is reported twice. `b4_own` is B4 after B3m, the pieces B3m timed not
   timed again. `b4` is B3m's plus `b4_own`, which counts each piece B4 used once. B4 planned
   alone would time only the pieces it needs: `b4` also counts B3m's root trees and any piece only
   B3m asked about.
3. **Spins** are counted from the ledger: one in a whole plan's probe and one before each of its
   batch tries (deviation 4). B3m's pieces and root trees have none. Deviation 4's second report
   takes 0.1 s per spin from `planning.tsv`'s times.
4. **B3m's choice is checked in E0** as B4's plans are, which is before E1 as §5 asks. If it
   fails, B3m has no plan at n: `plans.tsv` has no `b3m` line there, and `checks.tsv` holds the
   verdict.
5. **The time limit counts from the process's start**, its preflight included. It is checked after
   each planner call, at each ledger line and after each check. A part that hangs inside one call
   is stopped only by the watchdog outside the process (§6). Eval mode leaves its accuracy check
   out of the limit ([eval.md](eval.md) §9, reading 22).
6. **A planner with no plan at n** is timed all the same; its time is its time to find that out.
   `planning.tsv` notes it.
7. **A part's seed** is the slot runner's, `0x4643505345535331` plus K. The timer draws from it
   after the sentinel's preflight.
8. **B3m's and B4's planning times include the tool's own work** inside them: each plan's blob
   written to its file (§3, Memory), the ledger written as it goes, and the limit's checks. The
   planners' own times (reading 1) include none of it.

## 10. The two builds

§3 (Seeds and builds) runs the middle session of each set on a second binary, so that one layout
of the code cannot decide an outcome. Build 2 links the object files in the reverse of build 1's
order and adds `-falign-functions=64`. Nothing else differs.

| Build | Preset | Binary | Slots |
|---|---|---|---|
| 1 | `release` | `build/release/bench/fcp_slot` | S1, S3, E1, E3, T1, T3, E0, T0 |
| 2 | `release-b2` | `build/release-b2/bench/fcp_slot` | S2, E2, T2 |

```
cmake --preset release-b2 && cmake --build --preset release-b2 --target fcp_slot
fcp_launch --rehearsal --slot S2 --fcp-slot build/release-b2/bench/fcp_slot ...
```

**The link.** `fcp_slot` names all its object files on its link line, in both builds, and no
archive. From an archive the linker takes only the members it needs, in an order of its own, so
"build 1's order" would not be written down anywhere. The change adds five unused object files to
build 1. The linker writes a map beside each binary (`fcp_slot.map`).

**The check.** `tools/compare_builds.py` reads both build directories and fails unless:
- both come from the same code;
- every object's compile command is the same but for the flag and the build's own number;
- the link commands are the same but for the order of the objects, which is reversed;
- each binary's code lies in the order of its objects;
- both hold the same functions, and those that come from the same object have the same size up to
  padding;
- every function of build 2 starts at a multiple of 64 bytes.

Two things follow from the design and are counted, not refused:
- **Inline copies.** Several objects can hold a copy of one inline function or template instance,
  and the linker keeps the first. Reversing the order takes about 220 of them from another object.
  The C core has none: its functions come from the same files in both.
- **Pieces split off a function.** Clang does not align the cold pieces and shared pieces it splits
  off. Build 2 has about 150.

`tools/check_builds.sh` checks each build on its own: two clean builds in different directories give
the same SHA-256, and hold neither the path nor the commit (§2, the model freeze, step 3).
