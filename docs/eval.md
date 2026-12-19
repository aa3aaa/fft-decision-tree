# Eval mode

Status: **the ninth to thirteenth pieces of PR E of M4, all of eval mode**. Eval mode is
the only mode that times test lengths, and it starts only through the launcher (`docs/prereg.md`
§2). The ninth piece holds its rules for starting a slot, as functions of what GitHub and the Mac
say. The tenth reads that from GitHub (§4). With the eleventh the launcher runs a slot (§5), and
with the twelfth `fcp_slot`'s driver does (§6). The thirteenth adds the check of every plan against
the frozen accuracy file, E0's and T0's parts (§6), and the reader (§7):

```
fcp_launch --eval --status [--remote NAME]
fcp_launch --eval --slot SLOT --records DIR [--parts K] [--fcp-slot PATH] [--remote NAME]
fcp_launch --eval --push-record DIR [--remote NAME]
fcp_read --eval S|E|T|E0|T0 --out OUT [--remote NAME]
```

`--status` prints the four tags, the two builds, and for each slot its state, its attempts and
whether it may start. It starts nothing, and exits with 0, or with 2 when something cannot be read
or does not fit.

**No test length can be timed yet:** there is no `model-v1` tag, so no slot may start.

- Code, in the launcher's library: `bench/eval_rules.hpp` and `bench/eval_rules.cpp` (the rules),
  `bench/eval_world.hpp` and `bench/eval_world.cpp` (what is read), `bench/eval_start.hpp` and
  `bench/eval_start.cpp` (what a slot runs with). The run itself is the rehearsals', in
  `bench/launch.cpp` and `bench/slot.cpp`.
- Tests, in `fcp_launch_tests`: `tests/eval_rules_test.cpp`, on made-up records;
  `tests/eval_world_test.cpp`, on a bare repository in a temporary directory that stands in for
  GitHub; and `tests/launch_test.cpp`, which runs slots on a fake `fcp_slot`. They run no real
  slot, reach no network and time nothing. `tests/slot_test.cpp` (`fcp_slot_tests`) runs
  `fcp_slot`'s eval mode on a fake clock, with a made-up table that calls two train lengths test-A.

## 1. When a slot may start

`start_refusal` gives the first rule that a slot breaks:

| Rule | Prereg |
| --- | --- |
| the tag `model-v1` is on GitHub, and `freeze-end` is not | §2 |
| E1 to E3: the tag `eval-v1` is on GitHub | §2 |
| T0 to T3: the tag `analysis-frozen` is on GitHub | §2 |
| every earlier slot has finished, in the order S1–S3, E0–E3, T0–T3 | §3, Slots |
| no later slot has an attempt | §3, Slots |
| the slot itself may have another attempt (§2 below) | §3, Attempts |
| S3, E3 and T3: the Mac has started on a later date than the last attempt of the two slots before ended | §2 |

`build_refusal` holds the binary to `builds.tsv`: its SHA-256 must be the one listed for the slot's
build, which is build 2 for S2, E2 and T2 and build 1 for the rest. The file has the columns
`binary`, `build`, `sha256`, `clang` and `sdk`, and exactly two rows, both `fcp_slot`.

`parse_tags` reads `git ls-remote --tags`, so a tag that exists only on the Mac does not count. An
annotated tag stands for its commit.

## 2. The state of a slot

| State | When |
| --- | --- |
| untouched | it has no attempt |
| open | it may have another attempt |
| blocked | an attempt is unresolved, or its end or push time is not known |
| session | an attempt is valid; for E0 and T0, every length has a valid part or its 3 attempts, and at least one part is valid |
| ended | it has no session and gets no further attempt: an attempt stopped other than under (d), a void one was pushed more than 24 hours after its end, or 3 are void; for E0 and T0, any part stopped or was pushed late, or no part is valid |

A slot has finished when it has its session or has ended. A late push leaves a valid attempt of an
S, E or T slot valid (§3, Attempts). It ends E0 and T0 even when the part is valid (§3, Slots).

## 3. Blind

`blind_refusal` says whether a slot's times may be read (§3, Blind). S1 to S3 open together, once
all three have finished, and so do E1 to E3 and T1 to T3. E0 and T0 each open on their own. A slot
finishes only when every attempt of it is settled, so each has ended and been pushed.

## 4. What is read from GitHub

Nothing is guessed: whatever cannot be read, or does not fit, stops the command with its reason.

- **The tags**, with `git ls-remote --tags`.
- **`builds.tsv`**, from `model-v1`'s commit, never from the checkout.
- **The records**: each slot has the branch `raw/<slot>`, which holds
  `results/raw/<slot>-<k>/` for each attempt. They are read as the launcher reads a rehearsal's
  ([launch.md](launch.md) §2). Each start record must be eval mode's, of the slot and attempt that
  its directory names, and a part's length must be one of its slot's. The attempts must be numbered
  1, 2, … over all slots, so a lost record is noticed.
- **Push times**, from GitHub's activity list for each branch, through its command line `gh`. An
  attempt was received with the first push that brought the last commit to change its files.
- **That no record was rewritten**: the same list must show one creation of each branch, and then
  only pushes. A forced push or a deletion stops the command.

An attempt ended when its end record says. Without an end record, it ended when `launch.tsv` says.
If the launcher was lost with the attempt, `launch.tsv` was written later by hand, so the time its
files were last written counts instead (`rule-d.tsv`).

The Mac gives two things: when it last started, and its local date.

## 5. Running a slot

The run is a rehearsal's ([launch.md](launch.md) §3), with these differences:

- **It starts only when it may.** The checkout must be at `model-v1`'s commit with no tracked file
  changed, the slot free to start (§1), and `fcp_slot` the binary that `builds.tsv` lists for the
  slot's build.
- **E's and T's plan list must have what others decided**, or the slot does not start:
  - the B3m and B4 plans that E0's (T0's) valid parts chose, each of them and no other, and none at
    all when E0 (T0) ended early (§3, Slots);
  - vDSP's entry point by the rule that `model-v1` froze, which is E0's (T0's) `--vdsp`.
- **No option is typed.** `results/prereg/eval-args.tsv`, as `model-v1` has it, gives every option
  of `fcp_slot` for each slot, with the columns `slot`, `option`, `kind` and `value`. A `file` is a
  path under `results/`; a `value` is passed as it is.
  - Every slot has `--watchdog-s`, the six fits and `--accuracy`, and may have `--max-load15`.
  - S1 to S3, E1 to E3 and T1 to T3 also have `--list`.
  - E0 and T0 also have `--vdsp` and `--time-limit-s`. None may be left out, so every planner plans.
    They have no `--estimate`, which serves rehearsed plans only.
- **Every input file comes from a commit**, and is written to a new directory,
  `<records>/inputs-<slot>-<k>/`. `launch.tsv` names each file's path, commit and SHA-256.

  | File | Commit |
  | --- | --- |
  | the plan list of S1 to S3 | `model-v1`'s |
  | the plan list of E1 to E3 | `eval-v1`'s |
  | the plan list of T1 to T3 | the first on `main` that holds it |
  | every other file, for every slot | `model-v1`'s |

- **Its records** go to `raw/<slot>`, in `results/raw/<slot>-<k>/`.
- **E0 and T0 run every length of theirs**, from where they stopped. `--parts K` stops after K
  lengths, so that they can run over several nights.
- **An attempt that was never pushed stops the next one.** If `--records` holds an attempt with the
  next number, GitHub does not have it, and it must be pushed first.
- **It stays blind.** At the end it lists outcomes only, not the durations that a rehearsal's report
  shows.

A person should leave it running: an attempt that a person stops ends its slot with no session
(§3, Attempts). The launcher says so when it starts.

## 6. `fcp_slot` in eval mode

S1 to S3, E1 to E3 and T1 to T3 run as a rehearsal does ([slot.md](slot.md) §4): the same rounds,
flags, retries, ledger and void rules. The differences come before anything is timed, and each
refusal leaves no file:

- **Only the launcher starts it.** `--eval` needs the handshake, the launcher's commit and SHA-256,
  the heartbeat and the watchdog's time. There is no smoke in eval mode.
- **Every plan is checked against `accuracy-model-v1.tsv`** (§3, Attempts), as
  [accuracy.md](accuracy.md) §5 describes: all ten planners plan every length of the attempt again,
  and the list's plans must be ones that passed.
- **The start record** names the accuracy file and the six fits, each with the SHA-256 of the bytes
  that were read.
- **The list is the slot's whole set** (§3, Attempts): every test-A length for S and E slots, every
  test-B length for T slots, and no other. Each length has:
  - S slots: `b1fit_1..3` and `b2_1..3`;
  - E and T slots: also `b0`, `b1`, `b1prime`, `b2minus`, the 64 audit plans and, where vDSP has an
    entry point for the length, `vdsp`;
  - `b3m` and `b4` where they have a plan. A length with no valid E0 or T0 part has none (§3,
    Slots).
- **What the accuracy file leaves out must not be listed**, and is not missed: a planner or an audit
  place with no plan at the length, or with a plan that failed §4, which is never timed, under B3m's
  or B4's name either. About one
  audit plan in ten has no plan ([audit.md](planners/audit.md) §1), so the file must name those
  places too.

The records say `mode eval`.

**E0's and T0's parts** run as a rehearsal's do ([slot.md](slot.md) §9), with the same check first
and these differences:
- **The length** is a test-A length for E0 and a test-B length for T0.
- **The time limit** leaves out the time the check takes (reading 22).
- **B3m and B4 time every plan.** Nothing is rehearsed, whatever test length a piece holds.
- **Every planner plans**, so the six fits and `--vdsp` must be there, and the time limit with them.
- **A planner whose plan failed §4** at the length still has its planning timed. Its row is in
  `planning.tsv`, and the outcomes leave it out, since the plan is never timed.

## 7. Reading a set

`fcp_read --eval` writes the tables of a set from GitHub, once its times may be read
([reader.md](reader.md) §5).

## 8. Not yet

- `eval-args.tsv`, `builds.tsv`, `accuracy-model-v1.tsv` and the slots' plan lists themselves, at
  the model freeze, and test lengths in `fcp_slotlist`.
- E1's (T1's) list from S1's planners and E0's (T0's) choices.
- A fix of the launcher or the preflight, run from a commit on `post-freeze` (§2).
- How a person settles an unresolved attempt. Today any later change to its files would also count
  as a late push.
- The exploratory test-A runs after `freeze-end`.

## 9. Readings

Readings 1 to 14 were agreed by the author on 18 Dec 2026, as written here:
1. **No slot is skipped.** §3 times the slots "in this order", and also says that a slot that is not
   run is reported with the reason. The launcher has no way to skip one: a slot starts only when
   every earlier one has finished.
2. **An unresolved attempt blocks every slot**, until a person has settled it. Nothing is guessed.
3. **The push time is GitHub's**, not the Mac's. While it is not known, the slot is blocked.
   Exactly 24 hours is not late.
4. **"On a later date" is the Mac's local date** when the launcher runs.
5. **Finished includes ended without a session.** After S1's three void attempts, S2 still runs, as
   slots run "whatever the gate result".
6. **`builds.tsv` has two rows,** with the columns of §1, and its two SHA-256 must differ.
7. **An attempt lost with its launcher ended when its files were last written**, by the Mac's clock.
   The 24 hours and S3's, E3's and T3's later date go by that time.
8. **A record branch that was forced or deleted stops eval mode.** Its records can no longer be
   trusted to be all of them, so a person has to look.
9. **Every option comes from `eval-args.tsv`**, frozen by `model-v1` with the rest of
   `results/prereg/`. §2 asks for this of files; this does the same for the limits.
10. **"The first commit on `main`" follows `main` itself**: when a pull request brings T0's lists,
    it is the merge, not the commit on the branch.
11. **A slot's duration is blind too.** §3 names times and ratios, and a slot's length would tell
    something of both.
12. **"The slot's full candidate set" is the list of §6.** A list that lacks one of them is refused,
    so that a planner cannot drop out of a session unseen. Only `b3m` and `b4` may be absent without
    a word from the accuracy file.
13. **A plan that failed §4 leaves every slot**, S slots too, and its length stays with the plans
    that passed. The gate drops that length later (§4).
14. **The accuracy file names every audit place with no plan**, as it names a planner with no plan.
    The prereg says only that such a place "leaves the sample and is reported".

Readings 15 to 23 were settled on 19 Dec 2026, by the reviews that [outcomes.md](outcomes.md) §9
describes:
15. **The accuracy file has no line for vDSP, B3m or B4.** §2 asks for "every model-v1 planner's
    plan". vDSP has no plan bytes, and §5 and §6 have B3m's and B4's plans checked in E0 and T0.
16. **An audit place past a short length's last plan** is named "no plan", as one whose tree format
    v1 refuses (reading 14). Only n = 8 has fewer than 64 plans.
17. **A plan the loader rejects counts as failed.** It should never happen, and its length leaves
    the comparisons like any other failure, rather than stopping the slot.
18. **S slots check all ten planners**, though they time six: §3 says "the chosen plan of every
    model-v1 planner". A part checks its own length only, the one it plans.
19. **E0 and T0 take no θ0.** Its prediction sets only how often a rehearsed plan runs, and eval
    mode rehearses none.
20. **A failed plan's planning is timed all the same** (§6).
21. **Every file but the plan list comes from `model-v1`**, in every slot. §2 freezes them there, so
    a later commit on `main` cannot change what a slot reads.
22. **A part's time limit leaves this check out.** The limit counts from the process's start
    ([slot.md](slot.md) §9, reading 5), and §2 has E0's rehearsal set it. The rehearsal cannot make
    the check, so it cannot measure it either. The watchdog still stops a check that hangs.
23. **A list that does not have E0's (T0's) choices is refused** (§5), by the launcher before the
    slot and by `fcp_read` after it. A B3m or B4 plan lost on the way would leave best_N, and G
    would look better for it. Only E0's early end, or a length without a valid part, gives none.
