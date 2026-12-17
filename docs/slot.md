# The slot runner

Status: **the first piece of PR E of M4**. `fcp_slot` runs one attempt at a timing slot of
`docs/prereg.md` §3: S1 to S3, E1 to E3 or T1 to T3. It times every candidate of every length of a
plan list in 31 shuffled rounds, writes the attempt's ledger, and computes void rules (b) and (c).

For now it runs in **rehearsal mode only**: every length must be a train length (§2, Rehearsals).
Eval mode starts only through the launcher (§2), which is not built yet, so `fcp_slot` refuses it
before anything runs. E0 and T0, which plan rather than time, come in the next piece; so do the
launcher's tags, its pushes and build 2 (§6 below).

- Code: `bench/slot.hpp`, `bench/slot.cpp`, the tool `bench/slot_main.cpp`, and
  `bench/digest.hpp` (SHA-256 through CommonCrypto). The list maker `fcp_slotlist` (§8):
  `bench/slot_list.hpp`, `bench/slot_list.cpp` and `bench/slotlist_main.cpp`.
- Tests: `tests/slot_test.cpp` and `tests/slot_list_test.cpp` (`fcp_slot_tests`). They run the
  driver on a fake clock, plan with made-up θ, and time nothing. No test runs `fcp_slot`.

## 1. The command

```
fcp_slot --rehearsal --slot S1 --attempt K --list FILE --out DIR [--max-load15 X]
fcp_slot --rehearsal --smoke --slot S1 --attempt K --list FILE --out DIR
```

- `--slot` is S1 to S3, E1 to E3 or T1 to T3. The slot fixes the build (§3, Seeds and builds:
  build 2 for S2, E2 and T2). The binary refuses a slot of the other build. Only build 1 exists so
  far.
- `--attempt K` (1 to 999) sets the seed: SplitMix64 from `0x4643505345535331` ('FCPSESS1') plus
  K. The seed orders the lengths, shuffles the rounds and draws the buffer offsets.
- `--out` must be an existing, empty directory. A rehearsal may not write under `results/raw/`,
  which holds slot attempts only. A smoke run may not write under `results/` at all.
- A full run needs a Release build with `FCP_NATIVE` on. `--smoke` runs three rounds, from any
  build, and its (b) and (c) are not judged.

## 2. The plan list

The list is tab-separated, with `#` comment lines allowed. Its header is `n role tree sha256`, with
one line per (n, role). This is §3's plan-list form: each plan's tree, and the SHA-256 of its blob,
which the tool rebuilds and checks.
- **role:** a planner as `docs/outcomes.md` names them (`b0`, `b1`, `b1prime`, `b1fit_1..3`,
  `b2_1..3`, `b2minus`, `b3m`, `b4`), an audit plan (`audit_00` to `audit_63`), or `vdsp`.
- **tree:** the canonical text (`planner::to_text`). vDSP's line has `vdsp:dft` or `vdsp:fft`
  instead: its entry point at n.
- **sha256:** of the tree's blob, lowered forward and out of place as Stage B lowers plans. vDSP's
  line has `-`.

Before anything runs, the tool refuses the list unless all of these hold:
- every n is a train length;
- every (n, role) appears once;
- an S slot names only `b1fit_1..3` and `b2_1..3`;
- a vDSP line is not in an S slot, and vDSP takes its entry point at n;
- every other tree is one of n, lowers, and its blob's SHA-256 is the listed one.

The start record names the list by the SHA-256 of the bytes the tool parsed, not of the file read a
second time. `fcp_slotlist` (§8) makes lists.

## 3. Candidates

At each length, plans with the same bytes share one candidate, keyed by their SHA-256 (§3,
Candidates). vDSP's candidate is keyed `vdsp`. When `b2_1` is listed, the **twin** is added: a
second copy of B2_1's plan, keyed `twin`, with its own buffers at its own offsets. The candidates
of a length run in ascending key order, then the twin. The order of the rounds is shuffled, but the
order of the probes and of the rng's draws follows this order.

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
     idle gate, the 15-minute load average below `--max-load15`, and the bench lock;
   - `QOS_CLASS_USER_INTERACTIVE`;
   - the power assertion (`IOPMAssertionCreateWithName`, held until the process exits; §3, Void).

   If the preflight, the QoS class or the assertion fails, the exit is 6 and nothing is created.
   That failed preflight's log is the tool's output, with its time, which the launcher will keep
   (§3, Attempts: "logged with its time and output").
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

   The commit is `NA`: the launcher records it.
5. **Before timing**, a hook that the launcher will fill with the start record's push. It does
   nothing yet. If it fails, nothing is timed (exit 4).
6. **Per length, in the seed's order:**
   - a battery read (deviation 5);
   - the length's blobs written to files (§3, Memory);
   - B2_1's probe;
   - `run_length` with 31 rounds, which runs the opening sentinel, the shuffled candidates, the
     re-runs and the flags as Stage B and the A/A runs do;
   - the length's rows.

   A blob that cannot be written, or a B2_1 whose probe finds no m (§7, reading 7), stops the
   attempt there (exit 3).
7. **At the end:**
   - the final battery read;
   - deviation 5's battery report, which goes into `end.tsv`, never to stdout;
   - (b) and (c), into `void.tsv`.

**Blind (§3).** While it runs, the tool prints progress and flag counts only: each length's
position, n, candidates, missing cells and re-runs. It prints no time, ratio or battery read. The
sentinel's reference frequency is preflight output, which the start record holds anyway.

## 5. The output

| File | What |
|---|---|
| `preflight.tsv` | the preflight's time and checks, the sentinel's m, ns and reference frequency, and the guard |
| `start.tsv` | the start record (§4 step 4) |
| `ledger-<n>-<part>.tsv` | every batch of length n, probes and sentinels included, in `fcp_stageb`'s columns. A new part starts before a file would reach 50 000 000 bytes, so each is below 50 MB (§3, Ledger) |
| `power.tsv` | the preflight's battery read, one before each length, and the final one (deviation 5) |
| `cells.tsv` | one row per candidate of each length that ran: n, key, the roles it stands for, m, T, rounds kept, missing |
| `times.tsv` | `docs/outcomes.md` §1's times table: n, session (the slot), key, t01 to t31. `fcp_outcomes` reads E and T sessions only; an S slot's is for the ledger reader |
| `gate-times.tsv` | S slots: `docs/gate.md` §1's table, T of the six gate roles and the twin, `NA` where missing or not listed |
| `void.tsv` | (b) and (c), with their counts, per band |
| `end.tsv` | the order of the lengths, how many were begun and how many done, the re-runs, the end time, the wall time, the exit, and the battery report |

**Void rules (§3).**
- (b) is the share of logical batches still flagged after their re-runs: one per round try and
  candidate, the sentinel included (deviation 4). It holds above 10%.
- (c) is the share of the list's lengths that are missing. For an S slot, "missing" means missing
  for the gate: a listed `b1fit_f` or `b2_f`, or the twin, is missing. For other slots it means
  missing for G: `b1fit_1`, `b2_1` or the twin. It holds above 10% overall, or above 25% of one
  size band's lengths.
- Exactly 10% (or 25%) does not hold.
- Neither is judged for an attempt that stopped before its end, or for a smoke run. Rule (d), and
  whether a stop counts as void, is the launcher's to record.

## 6. Not yet

- Eval mode:
  - the launcher's tags from GitHub and `builds.tsv`;
  - the refusals of §2 (the binary's SHA-256, `eval-v1`, `analysis-frozen`, S3 after a reboot on a
    later date, the plan lists against the tagged ones);
  - the commit in the start record;
  - its push before timing, and the push within 24 hours (E2: a branch `raw/<slot>`).
- The preflight's check of every plan against `accuracy-model-v1.tsv`, and eval lists. The
  planning half of that step is `fcp_slotlist` (§8).
- Build 2: the `release-b2` preset with `-falign-functions=64`, and the link in the reverse of
  build 1's load order (E3).
- The watchdog of rule (d): no batch ending within a time fixed at `model-v1`.
- E0 and T0: B3m and B4 through the in-context timer, and the planning time of every planner
  (`docs/planners/b3m.md` §9).
- The ledger reader: the times and plans tables from `results/raw/`, with (b) and (c) computed
  again from the files.

## 7. Readings for the author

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

**To check in the first rehearsal.** The power assertion is new to the timing path: `fcp_aa` and
`fcp_stageb` never held one. If it leaves a thread in the process, that thread's wakes inside a
batch would show as flags 1 and 3. `power.tsv`'s `threads` column shows the count: two, as in
every session since deviation 5, means it adds none.

## 8. Making a list: `fcp_slotlist`

`fcp_slotlist` plans every length of a slot with every planner the slot times, and writes the
slot's list (§2). It plans and lowers; it times nothing, so it may run at any load. It is the
planning half of the launcher's preflight step (`docs/prereg.md` §2, the model freeze: "the chosen
plan of every model-v1 planner, and every audit plan"). The other half, the check against
`accuracy-model-v1.tsv`, needs `model-v1`.

```
fcp_slotlist --slot SLOT --rehearsal --out FILE (--n N[,N...] | --lengths FILE)...
             [--b2_1 THETA] [--b2_2 THETA] [--b2_3 THETA]
             [--b1fit_1 THETA] [--b1fit_2 THETA] [--b1fit_3 THETA]
             [--vdsp none|dft|fft-else-dft] [--audit K] [--partial]
```

- **Lengths:** every one must be a train length, checked before any planner runs: no fitted
  planner (B2, B2⁻, B1′-fit, Stage A's prior) runs on a test length before step 1 of §2.
  `--lengths` reads one per line, with `#` comments.
- **What it lists**, per length, in this order:

  | Slot | Lines |
  |---|---|
  | S1 to S3 | `b1fit_1..3`, `b2_1..3` (`fcp_slot` adds the twin) |
  | E1 to E3, T1 to T3 | `b0`, `b1`, `b1prime`, `b1fit_1..3`, `b2_1..3`, `b2minus`, `audit_00` to `audit_63`, `vdsp` |

  `b2minus` is B2⁻ with B2_1's θ. `fcp_fit` writes each θ file (`--out-b2`, `--out-b1fit`). The
  audit places are `fcp_audit`'s sample: SplitMix64 restarted at `kAuditSeed` for each length.
  B3m's and B4's lines come from E0 and T0, which plan by timing. They are not this tool's.
- **A full list** needs all six θ and, in an E or T slot, all 64 audit places and a `--vdsp` rule.
  `--partial` lifts those three, for smoke runs and tests; its list says so in its first line.
- **vDSP's entry point:** `model-v1` fixes the rule from train timings. Until then `--vdsp` says
  which: `dft` takes the DFT routine wherever vDSP has it, and `fft-else-dft` takes the FFT routine
  at the powers of two, else the DFT routine.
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
