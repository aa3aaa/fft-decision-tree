# Eval mode

Status: **the ninth to thirteenth pieces of PR E of M4, all of eval mode**. Eval mode is
the only mode that times test lengths, and it starts only through the launcher (`docs/prereg.md`
§2). The ninth piece holds its rules for starting a slot, as functions of what GitHub and the Mac
say. The tenth reads that from GitHub (§4). With the eleventh the launcher runs a slot (§5), and
with the twelfth `fcp_slot`'s driver does (§6). The thirteenth adds the check of every plan against
the frozen accuracy file, E0's and T0's parts (§6), and the reader (§7):

```
fcp_launch --eval --status [--remote NAME]
fcp_launch --eval --slot SLOT --check-list FILE [--remote NAME]
fcp_launch --eval --slot SLOT --records DIR [--parts K] [--fcp-slot PATH] [--remote NAME]
fcp_launch --eval --push-record DIR [--remote NAME]
fcp_launch --eval --settle ATTEMPT [--as CAUSE --evidence TEXT] [--remote NAME]
fcp_read --eval S|E|T|E0|T0 --out OUT [--remote NAME]
```

`--status` prints the four tags, the two builds, and for each slot its state, its attempts and
whether it may start. It starts nothing, and exits with 0, or with 2 when something cannot be read
or does not fit. `--check-list` starts nothing either (§5).

**Test lengths may be timed since the tag `model-v1`**, pushed at 2026-12-26T22:06:41Z. `--status`
then gave S1, and S1 alone, as a slot that may start.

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

**An unresolved attempt** is one that was cut off, where rule (d)'s check
([launch.md](launch.md) §3) could not say what stopped it. For example, a Mac that runs out of
battery leaves no shutdown record, so the check cannot tell that from a held power button. No slot
starts until the author settles it:

1. If the launcher was lost too, `--push-record DIR` first, within 24 hours. It runs the check.
2. `--settle S2-4` shows what the check found and the causes to choose from. It changes nothing.
3. `--settle S2-4 --as CAUSE --evidence TEXT` pushes one file, `settled.tsv`, to the attempt's
   directory. It cannot be taken back or done twice.

| Cause | The attempt is |
| --- | --- |
| `panic`, `power`, `battery`, `thermal`, `update`, `memory`, `harness` | void under (d): the slot may have another attempt |
| `person`, `unknown` | stopped, not under (d): the slot ends |

The cause alone gives the outcome, so an attempt can never be settled as valid. A cause under (d)
needs a record that shows it, which TEXT names: the kernel's reason for the last shutdown
(`sysctl kern.shutdownreason`), the battery's history (`pmset -g log`), or a report in
`/Library/Logs/DiagnosticReports`. With no such record the cause is `unknown`. The attempt's times
stay blind, and are no evidence.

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
  `settled.tsv` does not count, so an attempt settled days later was not pushed late (§2). Any other
  file changed after 24 hours still is a late push.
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
- **A fix of the launcher** may run instead (§2 of the prereg). Its commit must be on GitHub's
  branch `post-freeze`, come after `model-v1`, and leave `results/prereg/` as it was. `launch.tsv`
  says which tree the launcher ran from. A slot still reads every file from the commits below.
- **E's and T's plan list must have what others decided**, or the slot does not start:
  - the B3m and B4 plans that E0's (T0's) valid parts chose, each of them and no other, and none at
    all when E0 (T0) ended early (§3, Slots);
  - vDSP's entry point by the rule that `model-v1` froze, which is E0's (T0's) `--vdsp`.

  **`--check-list FILE`** asks this of a list before it is committed, and exits with 0 only when the
  slot would start on it. It matters because a wrong list can never be put right: `eval-v1` does not
  move, and of T's lists the first on `main` counts. So it also refuses a list when GitHub already
  has another. `fcp_slotlist` cannot ask, since it does not read the records: without `--choices` it
  makes a list with no B3m and B4 plans, which is right only when E0 (T0) ended early.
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
([reader.md](reader.md) §5). `eval/reports.py` makes every report of the set from them
([figures.md](figures.md) §1).

## 8. Not yet

- The lists of E1 to E3 and of T1 to T3, which need E0's and T0's choices
  ([freeze.md](freeze.md) §2). The S slots' list, `accuracy-model-v1.tsv` and `builds.tsv` are in
  `results/prereg/`.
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

Readings 24 to 27 were agreed by the author on 23 Dec 2026, as written here:

24. **The author settles only what rule (d)'s check left unresolved**, once, and never as valid
    (§2). What the harness or the check found is not changed by hand.
25. **Without a record that shows a cause under (d), the attempt was stopped**, and its slot ends.
    Rule (d) asks for what "the system log shows", so what a person remembers is not enough.
26. **Settling an attempt is not a late push**, and has no deadline. The attempt's own files must
    still be on GitHub within 24 hours.
27. **A fix on `post-freeze` is checked for where it is, not for what it does** (§5). That it
    changes no threshold is for its deviation entry to say. It can mend the launcher only: the
    preflight is part of `fcp_slot`, and a changed `fcp_slot` is not in `builds.tsv`.

## 10. The whole run, as commands

From the tag `model-v1` to `freeze-end`. `RAW` is a directory outside the checkout. `fcp_launch`
finds build 1's `fcp_slot` beside itself. `B2` is build 2's, which step 3 of the freeze left in
`OUT-B2/1/build/release-b2/bench/` ([freeze.md](freeze.md) §2).

| | On | Command |
| --- | --- | --- |
| 1 | `model-v1` | `fcp_launch --eval --slot S1 --records RAW` |
| 2 | | `fcp_launch --eval --slot S2 --records RAW --fcp-slot B2` |
| 3 | | restart the Mac, on a later date than S1 and S2 ended |
| 4 | | `fcp_launch --eval --slot S3 --records RAW` |
| 5 | | `fcp_read --eval S --out results/eval/S`, then the reports, the figures and the README ([figures.md](figures.md) §1) |
| 6 | | `fcp_launch --eval --slot E0 --records RAW`, over as many nights as it takes (`--parts K`) |
| 7 | | `fcp_read --eval E0 --out results/eval/E0` |
| 8 | `main` | `fcp_slotlist --eval --slot E1 --choices results/eval/E0/choices.tsv --out results/eval/e-slots.tsv` |
| 9 | | `fcp_launch --eval --slot E1 --check-list results/eval/e-slots.tsv` (§5); then commit `results/eval/`, push, and tag the commit `eval-v1` |
| 10 | `model-v1` | E1, E2 with `B2`, a restart, E3: as 1 to 4 |
| 11 | | `fcp_read --eval E --out results/eval/E`, then as in 5 |
| 12 | `main` | commit the reports, the figures and the README, push, and tag the commit `analysis-frozen` |
| 13 | `model-v1` | T0, as 6 and 7, to `results/eval/T0` |
| 14 | `main` | `fcp_slotlist --eval --slot T1 --choices results/eval/T0/choices.tsv --out results/eval/t-slots.tsv`, and `--check-list` for T1; then commit and push, with no tag |
| 15 | `model-v1` | T1, T2 with `B2`, a restart, T3 |
| 16 | | `fcp_read --eval T --out results/eval/T`, then as in 5 |
| 17 | `main` | commit, push, and tag the commit `freeze-end` |

- **On `model-v1`** means `git checkout model-v1`: the launcher refuses any other commit.
  `fcp_slotlist --eval` runs on any commit of `main` after step 1 of the freeze, and its lists are
  committed on `main`.
- **Between slots**, `fcp_launch --eval --status` says what may start next, and why the rest may
  not.
- **One command opens a set** (steps 5, 7 to 9, 11, 13, 14 and 16), from a checkout of `main`:
  `python3 -I eval/open_set.py --bin BUILD SET`, with S, E0, E, T0 or T for `SET` and `model-v1`'s
  `build/release` for `BUILD`. For S, E and T it makes the tables, the reports, the figures and the
  README, and holds every report to the second version of the statistics
  ([outcomes.md](outcomes.md) §10). For E0 and T0 it makes the tables and the next list, and checks
  the list; the checkout must be clean and on a commit of GitHub's `main`, so the last set's commit
  is merged first. It moves everything into `results/eval/` at the end, so a step that fails changes
  nothing. The commit, the push and the tag stay with the author.
- **The tags must be on GitHub** (`git push origin TAG`). A tag on the Mac alone does not count.
- **After every tag, start record and attempt pushed**, its commit and push time go into
  `docs/prereg-provenance.md` within a day (`docs/prereg.md` §0), never while an attempt runs.
  `python3 -I eval/provenance.py` says which rows of the attempts `main`'s page still lacks, and
  `--write docs/prereg-provenance.md` adds them, all from GitHub. It never prints a time. The tags'
  rows are added by hand.
- **So no run of slots or parts may last a day.** The first start record's row is due 24 hours
  after its push, and cannot be added while the next part runs. `--parts K` ends a run in time, and
  the next one starts once the rows are on `main`.
- **If a slot is blocked** by an unresolved attempt, settle it first (§2).
- **If E0 or T0 ended early**, `fcp_read` writes no `choices.tsv`, and the list is made without
  `--choices` ([reader.md](reader.md) §5).
- **Do not rebuild.** Checking out `main` and `model-v1` in turn does not change the binaries. A
  slot runs the copy whose SHA-256 is listed.

## 11. The dry run

On 23 Dec 2026 the freeze ([freeze.md](freeze.md) §2) and all of §10 ran end to end in a scratch
clone, with the real tools. After `model-v1` a fault in a frozen file can only be reported, and
until then each tool had been tested alone. On 26 Dec it all ran again, since frozen files had
changed.

**What was not real:**
- **The time.** `fcp_slot` ran on a virtual clock. A plan's time was what B2_1 predicts, with 0.5%
  of noise, so nothing was timed, and no number from it means anything.
- **The lengths.** A made-up table of 86 train lengths up to 5,000 called 35 of them test-A and 17
  test-B. No test length was used.
- **GitHub.** A bare repository on the Mac stood in for it, with a hook that kept the push times.
  The date of the Mac's last start was given to the launcher.

**First with nothing going wrong.** `fcp_freeze check` found the commit ready, and every slot had
its session. Each wrong start that was tried was refused: a slot out of order or run twice, the
other build, no restart before S3 and E3, a tag missing, another commit, and times read early. With
B2_1 planted as the best model, the gate passed 9 of 9 and G was 100%.

**Then with faults planted:**

| Fault | What happened |
| --- | --- |
| three batches in ten flagged in S1's first attempt | void under (c); the second attempt was valid |
| every batch at one length flagged in S2 | the length left the gate set, "missing in S2" |
| E0's parts past their time limit at four lengths | three void attempts each, then no B3m or B4 plan there |
| `fcp_slot` killed in E2 | E2 ended with no session: no G on test-A, and each attempt reported by itself |
| `fcp_slot` killed in a part of T0 | T0 ended early: T1 to T3 ran without B3m and B4, the gate was read, and G was not computed |

**What it found**, both mended:
- `fcp_gate --above-64` and `--without` did not say so when they took no length out, and
  `tools/plot.py` then refused every figure. The report now opens with the choice.
- Nothing checked E's or T's list before it was committed for good. `--check-list` does.

**The second run**, on 26 Dec 2026, was on commit `4a705cc`: with `--settle`, a launcher fixed on
`post-freeze`, B4 keeping trees in place of plans, the battery read during a part, and the two
limits of [rehearsals.md](rehearsals.md) §7 in `eval-args.tsv`. Both halves above gave the same
results, and it found nothing to mend. New among the faults:

| Fault | What happened |
| --- | --- |
| `fcp_slot` killed in E1, with a crash-report folder that could not be read | unresolved, and no slot could start. `--settle` refused to settle it without evidence, to settle it twice, and to settle an attempt that was judged already. Settled as `battery`, it was void under (d), and E1's next attempt was valid |
| a fix of the launcher | refused while it was on the Mac alone, and when it changed `results/prereg/`. Once on `post-freeze`, E3 ran from it, and `launch.tsv` says so |

A change to a frozen file before `model-v1` is a reason to run it again.

**The third run**, on 27 Dec 2026, was on the same commit and for the two tools in `eval/` that came
after the tag. `eval/reports.py` made all 20 reports that the first two runs had made by hand, byte
for byte. `eval/provenance.py` gave the 61 attempts their rows, and the 122 push times in them were
the ones the hook had kept.

**The fourth run**, on 29 Dec 2026, was again on `4a705cc`, for `eval/open_set.py` and for the
README's section, which only made-up tables had tested. The command opened each of the five sets
when its turn came, and the slots ran from the lists that it made. The tables of S and E0 and all of
S's reports were, byte for byte, the ones that the steps by hand had made. It found two things, both
mended before a set was opened:
- E0 was read for a minute, and then refused because the checkout's commit was not on GitHub's
  `main`. The command now checks that first.
- The README called an interval "−0.1% to 0.0%, which does not contain 0". An end that is not 0 now
  has enough digits to show it. The sentences are the same.

**The fifth run**, on 30 Dec 2026, was on `4a705cc` with the tools of `main`. It was the first in
which opening a set also ran `eval/recheck.py` on a whole study. The second version agreed with all
20 reports of S, E and T, line by line. Nothing had to be mended.
