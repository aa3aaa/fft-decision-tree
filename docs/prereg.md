# Pre-registration

The annotated tag **`prereg-v1`** freezes this document, `results/prereg/lengths.tsv`, the script
that made it (`tools/gen_lengths.py`) and `docs/plan.md`, as of the tagged commit. It is pushed
before any transform is timed.

- Where this document and `docs/plan.md` differ, this one governs. It replaces the "Metrics" part
  of `docs/plan.md` §4 in full. Plan §4's "Measurement protocol" stays in force, as made exact in
  §3.
- Where both are silent, the behaviour of the code frozen by `model-v1` (§2) is the definition.

## 0. Freezes and deviations

| Tag | Pushed | What it freezes |
|---|---|---|
| `prereg-v1` | before any timing | this document, the lengths, the plan |
| `model-v1` | before any test-length timing | every piece of code that plans, runs, times or analyses, the fits, the audit sample and the two headline binaries (§2) |
| `eval-v1` | after E0, before E1 | the plans B3m and B4 chose in E0 (§3) |
| `analysis-frozen` | before T0 | the gate output, the M5 outputs, and the figure and table code |
| `freeze-end` | after the test-B outputs are committed, or once every T slot has ended or been reported as not run | nothing: it ends the freeze of §2 |

- There is exactly one of each tag. None is moved, deleted or pushed again.
- **Deviations.** A deviation is its own commit adding an entry to `docs/prereg-deviations.md`:
  what changes, why, and which results it can affect. Its date is GitHub's push time. It applies
  only to data collected and analyses run after that push. Whenever a deviation is pushed, every
  outcome of §5 and §6 is still reported first as written in `prereg-v1`, and the deviated
  version is reported next to it, never in its place. The `model-v1` code computes the outcomes
  as written (where the text is silent, it is the definition). After `model-v1`, an outcome as
  written is that code's output on the slot data as measured. It stands even if a bug is later
  found in that code, the harness or a planner, and the corrected result is reported next to it.
  If an outcome as written cannot be computed, the report says why.
- **Evidence and its limits.** The evidence that each step came first is GitHub's record of the
  push, in a private repository whose owner could in principle rewrite it.
  - After each push of a tag, a start record, an attempt's ledger or a deviation, its commit SHA
    and GitHub's push time (from the repository's activity log) are added to
    `docs/prereg-provenance.md` within a day, never while an attempt runs. That file is in every
    published tree.
  - If the repository is published from a fresh history (`docs/plan.md` §10), the original
    private repository is kept, unaltered, for audit.

## 1. Lengths

`tools/gen_lengths.py` makes them deterministically: seed `0x4643505052454731` ('FCPPREG1'), its
own SplitMix64 generator, rejection sampling and Fisher–Yates shuffle, with no use of Python's
`random`. CI checks that the committed file is byte for byte what the script makes, and that this
document states its SHA-256 (`tools/gen_lengths.py --check`). The frozen file has SHA-256
`0e59170134deb2c12654d35cb18490f7be23629dfbde216e5bb08552694e81c3`.

**Classes.** Every N in [8, 2^20] gets the first class whose rule it meets:

| Class | Rule | Sampled (train + test) | Stress rows |
|---|---|---|---|
| `pow2` | N = 2^k | all 18 | 0 |
| `prime_smooth` | N prime and N − 1 7-smooth | 76 | 1 (65537) |
| `prime_rough` | N prime and N − 1 not 7-smooth | 76 | 5 (509, 1019, 1031, 2039, 4079) |
| `large_pf` | N composite, largest prime factor > 7 | 76 | 2 (4095, 4097) |
| `coprime` | N 7-smooth, not a power of two, at least 3 distinct prime factors | 76 | 0 |
| `smooth` | N 7-smooth, not a power of two, 1 or 2 distinct prime factors | 76 | 0 |

The file has 406 rows: 398 sampled and 8 stress. Strata and counts always select by the `split`
column, never by class alone.

**Sampling.** For every class but `pow2`, 76 lengths are drawn so that each octave
[2^k, 2^(k+1)) that has members gets an equal share to within one. The shares are dealt
round-robin from the smallest octave up, so the remainder goes to the smallest octaves, and an
octave with too few members passes its share on. Within each octave the lengths are drawn by a
seeded shuffle.

**Split.** Within each class, the chosen lengths are sorted and cut into blocks of 5
consecutive lengths. Each block gets a shuffled copy of (train, train, test-A, test-A, test-B),
and the last, partial block takes the first labels of its shuffle. Every full block, and so every
size range except the largest sampled lengths of each class, is split 40 / 40 / 20. The result is
160 train, 158 test-A and 80 test-B lengths.

**Stress (dev) set.** These lengths are kept out of every class sample, are labelled `stress`,
and never appear in a train or test result: 509, 1019, 2039, 4079, 1031, 4095, 4097, 65537.

**Size bands:** [8, 2^8), [2^8, 2^12), [2^12, 2^16), [2^16, 2^20].

## 2. Who may time what, and when

| Set | Timing allowed | Use |
|---|---|---|
| train | any time, any mode, within the node rule below | fitting, all tuning, debugging, rehearsals, setting the harness thresholds |
| stress | dev mode | planner robustness and correctness; never in a headline result |
| test-A | eval mode only, after `model-v1`: slots S1–S3, then E0–E3 (§3) | the M4 gate and the M5 headline |
| test-B | eval mode only, after `analysis-frozen`: slots T0–T3 (§3) | confirmation of the headline; no decision depends on it |

**What timing a length means.** A length N is timed when any program measures the run time of a
plan whose top-level transform has length N, or of a node of such a plan in its context (for
example a child at its in-parent strides, or a convolution).
- **Node rule.** Until `freeze-end`, outside eval mode, a node whose length is a test length is
  never timed on its own (the Kernels exceptions below aside), even inside a train plan: train
  plans are timed whole. So until `freeze-end`, outside E0 and T0, B3m and B4 plan only train
  lengths, and only in **rehearsal mode**. There, a node whose length is a test
  length is run exactly as it would be timed, untimed calls and batches included, but no clock or
  counter is read for it, and its B1′ op count, scaled by a constant fixed in the code, stands in
  for its time. Rehearsal mode is frozen with B3m and B4 and is never used in E0 or T0.
- **Kernels.** The codelets for N ∈ {2, 3, 4, 5, 7, 8, 16} and the generic direct DFT may be timed
  on their own, at any stride, by `bench/micro` at any time (Stage A in `docs/plan.md` §3). Their
  results are never used as T for any N. In `bench/micro`, the generic direct DFT is timed only
  at lengths that are not test lengths.
  - Of the kernels Stage A times, the radix-8 codelet is the only one that is also the whole plan
    for a test length (N = 8, test-B). Test-B results are reported with and without N = 8.
  - The M2 "context matters" test may time every codelet, the radix-8 codelet included, at
    in-parent strides, in train-length parents only.
  - Stage A sweep grids are defined by kernel, stride and size alone, and are committed before
    Stage A runs.
- Outside eval mode, nothing times a test length in this sense: not the harness, `ctest`
  durations, `time`, Instruments or vDSP.

**Eval mode and the launcher.** Outside eval mode, the harness refuses to time any test length.
Eval mode starts only through the launcher. The launcher reads the tags from GitHub, and reads
`results/prereg/builds.tsv` and every file the binary uses from the tagged commit, never from the
working tree. E1–E3 read B3m's and B4's plan lists from `eval-v1`, and T1–T3 from the first commit
on `main` that contains T0's plan lists, which every T1–T3 start record names. It refuses to
start:
- any slot unless the binary's SHA-256 is listed for that slot's build in `builds.tsv` as of
  `model-v1`;
- E1, E2 or E3 unless `eval-v1` is on GitHub, and any T slot unless `analysis-frozen` is;
- S3 (E3, T3) unless the Mac has booted since the last attempt of S1 and S2 (E1 and E2; T1 and
  T2) ended, on a later date;
- E1–E3 or T1–T3 when the plan lists they read differ from those above.

The start record lists the build and the SHA-256 of every file the binary reads. The binary
refuses a file that differs from the one named there. The launcher and the preflight run from the
`model-v1` tree, and the start record lists their SHA-256 too. A fix to either that changes no
threshold and no file a headline binary reads may be pushed as a deviation on `post-freeze` (§5)
and run from that commit, which the start record names, from the next attempt on. A slot may run any copy of a headline binary whose SHA-256 is listed in `builds.tsv`
as of `model-v1`. After `freeze-end`, the launcher starts exploratory test-A runs with any binary,
labelled as such.

**Untimed work on test lengths, until step 1 below,** is limited to code that does not depend on
the model:
- the core, the counting DP, plan enumeration and the audit sampler;
- B0, B1, B1′ and the M1 Stockham planner;
- accuracy, property and fuzz tests of their plans.

The fitted planners are not run on a test length before step 1: B2, B2⁻, B1′-fit, and any
prototype with fitted coefficients, Stage A priors included. Accuracy tests over test lengths
run as one test case, so no per-length duration exists.

**B0** (the report's tree) is pinned in M2, before any test length is timed, by a unit test of
its full tree (the family and split at every node). The test covers these 20 train lengths,
ranks 1, 10, 20 and 30 of each class's sorted train list:
- `smooth`: 10, 245, 10368, 500000
- `coprime`: 42, 720, 21168, 714420
- `prime_smooth`: 11, 421, 13721, 604801
- `prime_rough`: 23, 839, 27239, 785033
- `large_pf`: 26, 804, 20813, 555179

**The model-v1 planners** are B0, B1, B1′, B1′-fit_1..3, B2_1..3, B2⁻ (with B2_1's coefficients)
and the vDSP wrapper. B3m and B4 are frozen with them but plan test lengths only in E0 and T0,
because they time candidates. The vDSP wrapper picks its entry point (the DFT or the FFT routine)
by a rule fixed at `model-v1` from train timings; E1–E3 and T1–T3 time that one.

**The model freeze, in order.**
1. Everything step 3 lists, except `results/prereg/accuracy-model-v1.tsv` and
   `results/prereg/builds.tsv`, is committed, the six fits included. From then until the tag,
   code changes only to fix a failure that step 2 or step 3 finds, and each change is listed in
   the commit that adds `accuracy-model-v1.tsv`. Nothing is refitted.
2. The chosen plan of every model-v1 planner, and every audit plan, is checked for accuracy,
   untimed, on every test length (§4). The result file lists the SHA-256 of each plan it checks.
   Every planner breaks an exact cost tie by a fixed candidate order, never by memory address, so
   its plans are the same in every run and in both builds. The listed hashes are build 1's, and
   preflight checks those of every model-v1 planner but the vDSP wrapper, which has no plan
   bytes.
3. Each headline binary is built twice, from clean trees in different directories, and both
   builds must give the same SHA-256. Then the tag `model-v1` is pushed on a commit that
   contains:
   - the three fits of B2 and the three of B1′-fit (§5), with their coefficients;
   - every planner and baseline compared in §5 and §6: the model-v1 planners, B3m and B4;
   - the counting DP, the audit sampler, and the audit sample as a plan list (§6);
   - the core, the codelets and their generator, the lowering, and `ref/` (the double-double
     reference of §4);
   - the harness: preflight, launcher, the in-context and planning-time timers that B3m, B4 and
     E0 use, every threshold as a number, and the re-run and shuffle logic;
   - the analysis code for every quantity in §3 to §6, with CI running it on the fixtures of §5;
   - any decision under `docs/plan.md` §9's cut list that changes the E or T candidates. None is
     made after `model-v1`;
   - the vDSP wrapper's entry-point rule, and the time limit of one E0 or T0 part (§3);
   - `results/prereg/builds.tsv`: for each of the two headline binaries, its build (1 or 2),
     SHA-256, Apple clang version and SDK. The builds embed neither the commit nor the build
     path;
   - `results/prereg/accuracy-model-v1.tsv` (§4);
   - the null control of §5, and the ledgers of the rehearsals below, as train data.

From `model-v1` until `freeze-end`, CI on `main` checks `git diff --quiet model-v1 --
CMakeLists.txt CMakePresets.json core include ref planner model bench analysis
tools/gen_codelets.py results/prereg`. Everything `model-v1` freezes lives under those paths.
Code added later (figures) lives in `tools/plot.py` or `eval/`, and changes how no frozen source
is compiled. No binary other than the two listed in `builds.tsv` times a test length in a slot.
- Rehearsal ledgers and the null control live under `results/prereg/`.
- Slot ledgers and start records live under `results/raw/`.
- The `eval-v1` plan lists, B3m's and B4's accuracy results, T0's plan lists and the
  `analysis-frozen` outputs live under `results/eval/`.
- Pushes that change only `results/raw/`, `results/eval/` or `docs/prereg-provenance.md` run only
  the diff check and the provenance check.

**Rehearsals.** Before `model-v1`, the launcher rehearses an S slot, E0 and E1 in a rehearsal mode
that is not a slot, on train lengths. E0 is rehearsed with B3m and B4 in rehearsal mode (above),
on the three largest train lengths of `prime_smooth`, `prime_rough` and `large_pf`. Each rehearsal
runs the start record, pushes, ledger and void checks, and reports its duration, peak memory and
largest ledger file; E0's sets the time limit of one part.

## 3. Measurements

**Terms.**
- A **slot** is one of S1–S3, E0–E3 and T0–T3. An **attempt** is one try at a slot. A slot's
  **session** is its first valid attempt (for E0 and T0, see Slots).
- A **re-run** is a repeat of a flagged batch or round within an attempt.
- Attempts are numbered from 1 over all slots, in ledger order.
- (session, N) is **present** for the gate, or for G, when it is not **missing** for it (below).

**Unit.**
- For each (session, N, candidate), **T** is the median, over 31 rounds, of the time per transform
  of that round's accepted batch. 31 is odd, so ln of the median is the median of ln.
- Every test transform is planned and timed as one transform per call: the planner's root batch
  count is 1.
- A batch is m consecutive calls, where m is the smallest power of two for which one probe batch
  of that candidate takes at least 100 µs. The probe runs once per (session, N, candidate), before
  round 1. It is recorded in the ledger and is not data. The twin (below) uses B2_1's m.
- In each round, every candidate of N runs once, in an order shuffled by the session seed. Each
  timed batch follows one untimed call of the same candidate.

**Memory.** For each N, at most one candidate's blob, arena and buffers are allocated at a time,
besides the sentinel's. Each blob is kept in a file and read in before each of its batches. The
candidate is then loaded, its buffers are allocated at 128 B-aligned offsets drawn from the
session seed, its untimed call and timed batch run, and everything is freed.

**Seeds and builds.**
- Each attempt's seed is SplitMix64 seeded with `0x4643505345535331` ('FCPSESS1') plus the
  attempt's number. It orders the N, shuffles the rounds and draws the buffer offsets.
- Build 1 is Apple clang Release with `-mcpu=apple-m4`. Build 2 links the object files in the
  reverse of build 1's order and adds `-falign-functions=64`; nothing else differs.
- S1 and S3 run build 1 and S2 runs build 2; likewise E1, E3, T1 and T3 run build 1, and E2 and T2
  build 2. E0 and T0 run build 1.

**Flags.** Each is decided against references fixed before the attempt's first batch, never
against statistics of the attempt itself. Flags 1, 2, 3 and 5 belong to a batch and are decided
when it ends:
1. `ri_pcycles` ≠ `ri_cycles` over the batch, so it ran partly off the P-cores.
2. Its frequency (cycles per elapsed second) is more than 2% from the median frequency of the
   preflight's 31 sentinel batches.
3. The task's context-switch count (`task_info`, `TASK_EVENTS_INFO`) rose by more than c during
   it.
5. The host pageout count (`host_statistics64`, `HOST_VM_INFO64`) rose during it.

Flags 4 and 6 belong to a round:

4. Host load is above h over the window that ends with the round and lasts the longer of the
   round and 1 s. The load is the busy time summed over all cores, from `host_processor_info`
   (10 ms ticks), less the bench thread's own CPU time over the window (`thread_info`), as a
   fraction of one core's time over the window.
6. The round's opening sentinel batch is more than 3% from the preflight sentinel median.

The harness at `model-v1` sets the numbers c and h, and may replace 2% and 3%, using train
sessions only. Every start record prints the values in force, and none changes after `model-v1`.
The sentinel is a fixed plan for a train length.

**Re-runs and missing data.**
- A batch with flag 1, 2, 3 or 5 is re-run at once, after a fresh untimed call, up to 3 times. A
  round with flag 4 or 6 is re-run whole, after a 1 s pause, opening with a fresh sentinel batch,
  up to 3 times. The first unflagged re-run takes the flagged one's place, and every re-run is in
  the ledger.
- If every re-run of a batch is flagged, the cell (session, N, candidate) is **missing**. If every
  re-run of a round is flagged, every cell of that N in that session is missing.
- (session, N) is missing for the gate when B1′-fit_f, B2_f (any f) or the twin is missing there.
  It is missing for G when B1′-fit_1, B2_1 or the twin is missing. Any other missing candidate is
  left out of "best" for N in every session.

**Candidates.**
- Candidates are keyed by plan bytes. Planners whose plans for N serialise to the same bytes
  share one timed candidate, so their log ratio is exactly 0.
- **A/A twin.** In every session, each N also gets one candidate that is never shared: a second
  copy of B2_1's plan, with its own buffers at their own offsets, shuffled like any other
  candidate. a_{N,s} = ln T_s(twin) − ln T_s(B2_1) is the session's null.
- S slots time B1′-fit_1..3, B2_1..3 and the twin, for every test-A N.
- E1–E3 and T1–T3 time those, plus B0, B1, B1′, B2⁻, the plans B3m and B4 chose in E0 (T0), the
  audit sample, and vDSP for every N it accepts.

**Slots.** Test lengths are timed in fixed slots, in this order, whatever the gate result. A slot
that is not run is reported as not run, with the reason.
- **Gate (test-A):** S1, S2, S3; S3 after a reboot, on a later date than S1 and S2.
- **M5 (test-A):** E0 runs B3m's and B4's planning, whose measurements are part of those
  planners, and times every planner's planning of every test-A N. The chosen plans are committed
  and tagged `eval-v1`. Then E1, E2 and E3, with the roles of S1, S2 and S3.
- **E0 and T0 parts.** E0 (T0) is one slot run in parts, one length each, in ascending N. Each part
  is an attempt with its own start record, and plans only its own N in its preflight. Parts may
  run back to back in one launcher run, and only the first of such a run checks the load average.
  - E0 (T0) is blind as a whole: no person reads a time from any part until its last part has
    ended and every part is pushed.
  - A part that is void is repeated, at most 3 attempts per length. A length with no valid part
    gets no B3m or B4 plan; E1–E3 (T1–T3) time the other candidates there, with best_N taken over
    them, and the length is listed.
  - The harness stops a part that runs longer than the time limit fixed at `model-v1`, with its
    own error log; that part is void (d).
  - If a part stops for any reason other than (d), or any part is pushed late, E0 (T0) ends there,
    and every outcome that uses best_N, B3m, B4 or planning time is reported as not computed.
  - E0's (T0's) session is the set of its valid parts.
- **Test-B:** T0 to T3, defined as E0 to E3 on the test-B lengths. T0's plans are committed and
  pushed before T1. The analysis code frozen by `model-v1` runs on T1–T3 once, unchanged.

**Attempts.**
- **Preflight** runs before the start record, as `docs/plan.md` §4 lists it. It also plans every N
  of the slot (E0 and T0 parts: its own N) with every model-v1 planner, and fails if any plan's
  SHA-256 differs from the one in `accuracy-model-v1.tsv` (the vDSP wrapper has none, §2).
  "At least 30 minutes since any heavy job" is checked as a 15-minute load average below the
  value fixed at `model-v1` (E0 and T0 parts: only by the first part of a launcher run, see
  Slots). A failed preflight starts no attempt and is
  logged with its time and output.
- Every attempt covers every length of its set (E0 and T0: of its part) with the slot's full
  candidate set. There are no partial or smoke eval sessions; smoke tests use train lengths.
- **Start record.** Before its first measurement, an attempt writes its start record: attempt
  number, slot, build, binary SHA-256, the SHA-256 of every file the binary reads, commit, macOS
  build, seed, threshold values and preflight output. It is committed and pushed, and timing
  starts only after the push.
- **Blind.** While an attempt runs, the harness shows progress and flag counts only. No time or
  ratio from it is shown to a person, or read by any program other than the harness and the
  planners it runs, until it has ended and its ledger is pushed. S1–S3, E1–E3 and T1–T3 are each
  blind as a whole in the same way, until the last attempt of S3 (E3, T3) has ended and every
  attempt of the three is pushed.
- **Ledger.** Plain text under `results/raw/<slot>-<attempt>/`: one or more files per
  (attempt, N), each below 50 MB, plus the start record. B3m and B4 write one line per timed
  candidate: its node, context, plan hash, m and the three batch times. It is pushed within 24 hours of the attempt's end, whatever its outcome. Plan
  lists (the audit sample, B3m's and B4's choices) are committed as text: each plan's tree and the
  SHA-256 of its blob, which the planner rebuilds and checks.
- **Void.** An attempt is void only if:
  - (b) more than 10% of its batches are still flagged after their re-runs;
  - (c) more than 10% of its lengths are missing for the gate (S slots) or for G (E1–E3, T1–T3),
    or more than 25% of those in any one size band; or
  - (d) it stops before its end because the system stopped it (a kernel panic, a power, battery
    or thermal shutdown, a restart for an update, or a memory kill, as the system log shows), or
    because the harness ended itself on an error or by its watchdog (no batch ending within a time
    fixed at `model-v1`, or an E0 or T0 part past its time limit), with its crash report or error
    log. A stop that a person or another process caused, such as a signal whose crash report
    names another process as its sender, is not under (d).

  From `model-v1` until `freeze-end`, automatic macOS updates are off, and the harness holds a
  power assertion while an attempt runs. E0 and T0 parts are void only under (d). The harness computes (b) and (c) from the ledger. No
  other reason voids an attempt, including a reason found later.
- An attempt that stops before its end for any other reason is neither void nor valid: its slot
  ends with no session and gets no further attempt (E0 and T0 parts: see Slots). A late push does not change an attempt's
  status, but a slot whose attempt is pushed late gets no further attempt.
- A void attempt is repeated in the same slot, at most 3 attempts per slot (per length, for E0
  and T0 parts).
- If a gate slot ends without a session, the gate does not pass, and the report says why. If an
  E or T slot does, the outcomes that need it are reported as not computed.
- No other test-length session is run before `freeze-end`. After it, test-A may be timed again in
  eval mode to measure a deviation's effect, labelled exploratory. Test-B is never timed again.
- Every attempt is reported. A void or stopped attempt is reported next to its slot's result,
  with its reason and with the statistics of §5 (S slots) or §6 (E and T slots) on the lengths it
  completed.

## 4. Accuracy (a hard constraint, before any timing)

- Every candidate plan is error-checked, in the forward direction, before it is timed. A plan
  fails if any of the four inputs exceeds the bound, and a plan that fails is never timed. Plans
  timed inside B3m and B4 are not candidates in this sense (§6).
- **Inputs.** SplitMix64 is seeded with `0x4643504143435531` ('FCPACCU1'), restarted for each
  (plan, N). It draws, in this order: vector 1 (all real parts, then all imaginary parts),
  vector 2, vector 3, then an impulse index as `below(N)`. Each value is
  (x >> 11) · 2^−52 − 1, uniform in [−1, 1). The impulse is 1 + 0i at that index and 0
  elsewhere.
- **Bound:** ‖ŷ − y‖₂ / ‖y‖₂ ≤ 8·u·L, with u = 2^−53, L as defined in `docs/plan.md` §3, and the
  2-norm over the real and imaginary parts together. The reference y is a double-double DFT:
  - the naive O(N²) sum for N ≤ 16384;
  - above that, a double-double FFT. It agrees with the naive sum to a relative difference of at
    most 2^−80, in the same norm, on every N ≤ 16384 in `lengths.tsv`.
- **Which N are dropped** for the model-v1 planners is decided once, in step 2 of the model
  freeze (§2). The result is committed in `model-v1` as `results/prereg/accuracy-model-v1.tsv`.
  Any failure found then, its fix and the re-run are recorded in that commit. That file alone
  decides which N are dropped for the model-v1 planners, and nothing later adds or removes one.
  - For the gate, an N is dropped from all 9 conditions if any of B1′-fit_1..3 or B2_1..3 fails
    there.
  - Otherwise a planner's failure drops N from every comparison involving that planner, and it
    is reported as a correctness failure of that planner.
  - The audit plans are checked in the same step. B3m's and B4's plans are checked before E1
    (T1). A plan that fails leaves "best" and the audit sample, and is reported.

## 5. Primary outcome: the M4 gate

**Fits.** B2_f, for f = 1, 2, 3, is the B2 fit with seed `0x4643504649543031`,
`0x4643504649543032` or `0x4643504649543033` ('FCPFIT01' to 'FCPFIT03'). The seed sets the
training-plan sample and the cross-validation folds. B1′-fit_f is fitted on seed f's training
plans, with the same weights, folds and λ grid.

**B1′-fit**, the comparator, is B2's DP code, with B2's candidates and state. It keeps B2's
coefficients for the arithmetic of DFT ops (every codelet radix × kind, and the generic direct
DFT as B2 parameterises it), θ_cmul, θ_cadd and θ_op. Every other coefficient, the twiddle term
included, is fixed at 0 before fitting. The kept coefficients are fitted with B2's NNLS, ridge
prior (toward their Stage A values), weights and λ procedure, and VIF merges follow B2's VIF > 10
rule on B1′-fit's own design matrix. The `model-v1` code lists every B2 coefficient with its
group.

**Statistics.** All logs are natural.
- The gate set 𝒩 is the test-A N that are present for the gate in S1, S2 and S3 and not dropped
  for the gate (§4). The same 𝒩 is used for all 9 conditions. |𝒩| is reported with the N
  dropped, by reason. For every N that leaves 𝒩 or 𝒩_G as missing, the report gives
  ln T_s(B1′-fit_1, N) − ln T_s(B2_1, N) in each session s where it is present.
- For fit f and gate session s:
  - r_{N,s,f} = ln T_s(B1′-fit_f, N) − ln T_s(B2_f, N);
  - D_{f,s} = mean of r_{N,s,f} over 𝒩;
  - M_s = mean of |a_{N,s}| over 𝒩, the session's A/A floor;
  - Δ_{f,s} = D_{f,s} − M_s.
- **Bootstrap.** Each bootstrap restarts SplitMix64 at seed `0x4643504253545231` ('FCPBSTR1')
  and makes 10,000 replicates. In each replicate, for each class in the order pow2, smooth,
  coprime, prime_smooth, prime_rough, large_pf, it draws n_c indices with `below(n_c)` (the
  method of `tools/gen_lengths.py`) into that class's n_c members of the set, sorted ascending.
  Every statistic of a replicate is computed on that one resample, and a class with no member is
  skipped. With the replicate values sorted ascending:
  - a one-sided 95% lower bound is the 500th value;
  - a one-sided 95% upper bound is the 9,501st;
  - a two-sided 95% interval runs from the 250th to the 9,751st.

**The gate passes** if, for every fit f and every gate session s, the one-sided 95% lower bound of
Δ_{f,s} exceeds 0. That is 9 conditions, all required, so no multiplicity correction is applied.

- If the gate fails, the result is published as a negative result. A hybrid planner (model top-k,
  then measure) may be built and reported, but only as exploratory work (§7).
- **One freeze.** There is exactly one `model-v1`. The M4 gate is the output of the `model-v1`
  code on S1 to S3, and it stands whatever is found later.
  - From `model-v1` until `freeze-end`, no headline binary is rebuilt, whatever is found. A bug
    found in that window, even before S1, in any compared planner, the core, the harness or the
    analysis, is fixed as a deviation on the branch `post-freeze`, where CI skips the diff check.
    It reaches `main` after `freeze-end`.
  - Its effect is measured on train lengths, and after `freeze-end` may be measured on test-A
    (§3). It is reported next to every outcome it affects.
  - An analysis bug counts only if the `model-v1` code gives a wrong answer on a synthetic fixture
    with a known result, committed with the fix.
- **Fixtures.** CI runs the gate code on fixtures in `results/fixture/`. In one, B1′-fit and B2
  share every plan, and the gate must fail. Another has a planted effect of known size, and the
  gate must pass. A third fixes r and a for 150 N across the six classes, and CI checks that the
  gate code's 500th, 9,501st, 250th and 9,751st replicate values of Δ match, to a relative
  10^−12, those of a separate stdlib Python implementation of the bootstrap in `analysis/`.
- **Null control.** Before `model-v1`, the gate code that `model-v1` will freeze runs on one train
  session in which every train N has, for each f, a second copy of B2_f's plan, which plays
  B1′-fit_f, so r is A/A for every f. None of the 9 conditions may pass; a pass would be a bug in
  the gate code, fixed before `model-v1`. The result is committed in `model-v1`.
- **Calibration (`docs/plan.md` §4).** The null control, and the per-length calibration of §6, are
  the calibration that plan §4 asks for. Under A/A data E[Δ] = −E|a| < 0, so the gate is
  conservative by construction. G's guard (§6) needs none: when B1′-fit_1 is optimal, a held-out
  best gives E[denominator] ≤ 0 < mean |ā_N|.

## 6. Secondary outcomes (E1 to E3)

**G is the M5 headline.** The other outcomes here are secondary.

**The measured planners and the audit sample**, frozen by `model-v1`:
- **B3m** is a DP over B2's states and candidates in which each candidate of each state is timed
  in its context through the harness's in-context timer: the median of 3 batches by §3's batch
  rule, each after one untimed call. Ties go to the smaller plan bytes. For padded Rader and
  Bluestein, B3m and B4 consider the 4 smallest 7-smooth M in the candidate range and the
  smallest power of two in it, or all of them if there are fewer.
- **B4**: for N whose plan count, from the counting DP, is at most 5,000, every plan is timed as
  B3m times a candidate. Above that, B4 is **restricted-exhaustive**: every top-level choice
  (algorithm, split, and M as for B3m) is timed, with each child planned by B3m.
- B4's choice is its fastest timed plan that passes §4, checked in E0 (T0) in order of time.
  B3m's choice is checked before E1 (T1); if it fails, B3m has no plan at that N.
- **The audit sample**: 64 plans per test N. For each N, in ascending order, SplitMix64 restarts
  at `0x4643504155444931` ('FCPAUDI1').
  - The strata are the root's candidate kind in `docs/plan.md` §3 (items 1 to 7; DIT and DIF
    together; an adapter root takes its child's kind).
  - The 64 places are dealt one at a time, round-robin over the strata in that order, skipping any
    with no plans left.
  - Within a stratum, plans are drawn without replacement as ranks of the counting DP's plan
    enumeration. A rank below a count c is drawn by rejection on k 64-bit words, where k is the
    number of words needed to hold c − 1 (at least 1): x = Σ w_i·2^(64(i−1)) is accepted if
    x < 2^(64k) − (2^(64k) mod c), and the rank is x mod c.
  - If N has at most 64 plans, all are taken. A plan that the loader rejects or that fails §4
    leaves the sample and is reported.

**Gap closed.** G uses B2_1 and B1′-fit_1.

G = Σ_N mean_s [ln T_s(B1′-fit_1) − ln T_s(B2_1)] / Σ_N mean_s [ln T_s(B1′-fit_1) − ln T_s(best_N^(−s))]

- s runs over E1 to E3, and N over 𝒩_G: the test-A N present for G in E1 to E3 and not dropped
  for B1′-fit_1 or B2_1 (§4).
- **Held-out best.** For session s, best_N^(−s) is the candidate with the lowest mean ln T over
  the other two E sessions. Ties go to the lexicographically smaller plan bytes. The candidates
  are the chosen plans of B0, B1, B1′, B1′-fit_1..3, B2_1..3, B2⁻, B3m and B4, and the audit
  sample, among those that pass §4 and are measured in all three E sessions. vDSP is not a
  candidate. Choosing on other sessions removes the winner's curse from the denominator.
- **Interval.** G's two-sided 95% interval resamples N within class strata only, with the
  bootstrap of §5. E1 to E3 are fixed design slots, not a sample of sessions. A replicate whose
  denominator is ≤ 0 counts as +∞ if its numerator is > 0, and −∞ otherwise.
- **Guard.** Let ā_N be the mean of a_{N,s} over E1 to E3. G is reported only if the one-sided 95%
  lower bound of (denominator / |𝒩_G| − mean over 𝒩_G of |ā_N|), on the same resamples, exceeds 0,
  and the point estimate's denominator is > 0. Otherwise the result is "no gap to close".
- G is also reported for each E session alone, with the same best_N^(−s), a two-sided interval
  and no guard, and for fits 2 and 3, with B1′-fit_f and B2_f in place of fit 1 on their own 𝒩_G.

**Descriptive outcomes.** These come with no decision rule. Each uses the N of 𝒩_G at which the
planner or plan concerned is present in all three E sessions. Every p95 is the ⌈0.95·n⌉-th
smallest value, and every IQR runs from the ⌈0.25·n⌉-th to the ⌈0.75·n⌉-th.
- **Regret** of planner P at N: R_N = exp(mean_s [ln T_s(P) − ln T_s(best_N^(−s))]) − 1, which can
  be negative. Summaries: exp(mean over N of ln(1 + R_N)) − 1, the p95, and the largest R_N with
  its N named.
- **Kendall τ_b**, ties left as ties, per test-A N, between B2_1's predicted cost and ln T_s of
  that N's audit plans, computed per session and averaged over E1 to E3. Its session-to-session
  reference for N, which a perfect predictor can exceed, is the mean, over the three pairs
  (s, s′) of E sessions, of τ_b between ln T_s and ln T_s′ of the same audit plans. Both are
  reported as the median and IQR over N.
- **Prediction error** |ln T̂ − ln T_s| of B2_1's model, with T̂ in T's unit, pooled over
  (N, s, plan) for its own chosen plan and the audit plans: median and p95.
- Planning time, from E0, and break-even calls.
- **Per-class breakdowns.** `large_pf`, `prime_smooth` and `prime_rough` are also split by
  largest prime factor ≤ 64 (within reach of the generic direct DFT) versus > 64. The split is a
  function of N alone.
- The gate statistics, G and regret are also reported with the test N ≤ 64 removed.
- The vDSP column.
- **Test-B** confirms the gate if the gate condition of §5 holds on T1 to T3. It confirms G if G
  on T1 to T3 passes its own guard and the two-sided 95% interval of G(test-B) − G(test-A)
  contains 0. Replicate i of that difference pairs replicate i of test-A's bootstrap with
  replicate i of a test-B bootstrap restarted at `0x4643504253545232` ('FCPBSTR2'); the difference
  of two infinite values of the same sign is 0. If test-A's G is not reported, test-B's G is
  reported with no verdict. Either way, no decision depends on it.

**Per-length claims** ("X is slower than Y on N") are made only as complete tables, one per pair:
B1′-fit_1, B2⁻, B3m and vDSP, each against B2_1.
- A pair's family is every test-A N present for both in E1 to E3. It is fixed by the pair, not by
  the claim, and every N of it that passes is reported.
- For session s, d_{N,s,r} = ln t_r(X) − ln t_r(Y) over the 31 rounds, where t_r is round r's
  accepted time per transform. p_{N,s} is the two-sided exact sign-test p-value of the non-zero
  d_{N,s,r}, and 1 if there are none.
- One of the pair is declared slower on N only if, in each of E1, E2 and E3 separately, p_{N,s}
  survives Holm at α = 0.05 across the family, and the median of d_{N,s,r} has the same sign in
  all three.
- **Calibration** runs once, in the frozen code, on the twin pairs (twin against B2_1) of E1 to
  E3. A pair (N, s) fires if p_{N,s} < 0.05, unadjusted. For each size band with n pairs, of which
  X fire, claims about N in that band are made only if P(Bin(n, p0) ≥ X) > 0.05. p0 is the mean,
  over the band's pairs, of the exact null probability that p < 0.05, given that pair's number of
  non-zero rounds (0.0294 for 31).

## 7. Not pre-registered

Any result not defined in §3 to §6 is exploratory, and is labelled as such wherever it appears.
This includes:
- the hybrid planner, which, if built, is timed on train lengths only;
- the architecture case studies, cold-cache regimes, E_pred calibration and the factorial
  ablation;
- results from any build other than the two headline binaries in `results/prereg/builds.tsv`,
  NEON/FCMA, PGO, LTO and float builds included.

Whatever the headline binaries contain is part of the headline.
