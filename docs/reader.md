# The ledger reader

Status: **the seventh piece of PR E of M4**. `fcp_read` turns a slot's attempts into the tables
that `fcp_gate` ([gate.md](gate.md) §1) and `fcp_outcomes` ([outcomes.md](outcomes.md) §1) read.
It first works each attempt out again from its ledger, and refuses one whose own files say
anything else. It times nothing.

- Code: `bench/reader.*` (the replay, the checks, the tables), `bench/eval_read.*` (a set from
  GitHub) and the tool `bench/reader_main.cpp`.
- Tests: `tests/reader_test.cpp`, on attempts that `fcp_slot`'s code makes on a fake machine
  (`tests/slot_fake.hpp`); eval mode's on a bare repository in a temporary directory.

**Eval attempts are read one way only.** `docs/prereg.md` §3 (Blind) keeps a slot's times unread
until its sessions have ended and are pushed. `--eval` checks that (§5). The other commands read
rehearsals, and refuse an eval attempt wherever its files are.

## 1. The command

```
fcp_read --check --list FILE DIR...
fcp_read --tables --list FILE [--b2_1 THETA] --out OUT DIR1 DIR2 DIR3
fcp_read --parts --out OUT DIR...
fcp_read --null-control --list FILE --out OUT DIR
fcp_read --eval S|E|T|E0|T0 --out OUT [--remote NAME]
```

- `DIR` is one attempt's directory, as [slot.md](slot.md) §5 lists it. `--list` is the plan list
  it ran on, whose SHA-256 must be the one in each start record.
- `--check` takes any attempts of S, E and T slots, smoke runs among them and those that were cut
  off (§2), and writes nothing.
- `--tables` takes a slot's three attempts in order. `--b2_1` is B2_1's θ file, needed for E and T
  slots; its SHA-256 must be the one the list's comments give.
- `--parts` takes parts of E0 or T0.
- `--null-control` takes the null control's one attempt and writes an S slot's tables from it, read
  as S1, S2 and S3 ([gate.md](gate.md) §6).
- `OUT` must not exist. No table is written unless every attempt reads back.
- It prints counts and verdicts, never a time.

Exit status: 0 done; 1 an attempt's files do not agree with its ledger, or cannot give what was
asked, or an eval set cannot be read yet; 2 a usage error or an unreadable input; 3 `OUT` cannot be
written.

## 2. Checking an attempt

The replay goes by the ledger's lines, the plan list and the start record's thresholds. It is
written apart from `run_length`, so a slip in one shows as a disagreement between them.

1. **Each line** must read back to itself: every field, with ns per call worked out again from m
   and the ticks.
2. **The tries** of a length are told apart by their starts in `tries.tsv`.
3. **The probes** come first, one per candidate but the twin, each doubling m up to the first batch
   of 100 µs.
4. **Each batch's flags** 1, 2, 3 and 5 are worked out again from its counters, and flag 6 from the
   sentinel's time. A batch must be re-run while it is flagged, up to 3 times, and kept when it is
   not.
5. **Each round** must hold the sentinel and every candidate still being timed, once each, at its
   probe's m. A candidate that has stopped (deviation 12) may not come back within the try.
6. **A round** with a round flag must be run again, up to 3 times, and one without is kept.
7. **The cells, the tables and (b) and (c)** follow from the kept batches. `cells.tsv`,
   `times.tsv`, `gate-times.tsv` and `void.tsv` must be byte for byte what they give, and
   `tries.tsv`, `waits.tsv` and `end.tsv` must agree with them.

**What the ledger cannot show:**
- **Flag 4's load.** The ledger holds a marker for each round that failed, not the load of each
  round. The reader takes the marker's word.
- **A counter that could not be read** gives flag 1 and has no column. So flag 1 may stand without
  a visible cause; it may not be absent with one.
- **Rounding.** The start record and the ledger hold frequencies to 1 Hz and the sentinel's
  reference to 0.001 ns. A batch that close to a threshold could get the other flag here. The
  reader would then refuse the attempt, not change a number.

**An attempt with no end record** was cut off. The launcher settles those under rule (d)
([launch.md](launch.md) §3), and the reader refuses one until it has. After that it reads the
attempt up to the last length it completed, which is one whose cells are all in `cells.tsv`.
`fcp_slot` writes those when the length's last try has ended. The files may go on past that point,
but they must open with what the ledger gives for the lengths before it.

## 3. The tables

All three attempts must be valid: complete, not a smoke run, and not void.

| File | What |
|---|---|
| `sessions.tsv` | each session's attempt, its counts for (b) and (c), the same as §3 is written, and whether its outcomes as written can be computed |
| `gate-times.tsv` | S slots, and T slots for test-B's confirmation: the gate's times table |
| `excluded.tsv` | S and T slots: the lengths the gate drops, with the reason: a gate planner has no plan there (`no plan: ...`), or in eval mode one whose plan failed §4 (`accuracy: ...`) |
| `accuracy.tsv` | eval mode: each line of `accuracy-model-v1.tsv` at the slot's lengths that is not a pass, with its verdict. Its plan is never timed there, and §4 asks to report it |
| `times.tsv` | E and T slots: the 31 rounds of every candidate |
| `plans.tsv` | E and T slots: each planner's plan and the audit plans, by SHA-256, their order by bytes, and B2_1's predictions |
| `gate-times-written.tsv`, `times-written.tsv` | the times tables as §3 is written |

- **As written.** Without deviation 13, a length whose first try was lost is missing. The
  `-written` table has it so. It is written only when all three sessions stand under §3 as written.
  Otherwise `sessions.tsv` says "not computed" and why: (b) or (c) would have voided a session, or
  whether (b) would have depends on batches that deviation 12 left out.
- **Deviation 12 has no table of its own.** A cell it stops is missing either way. Only (b)'s
  count can differ.
- **The order of the plans** compares their first 4096 bytes, and whole plans only where those
  agree, since a plan can be hundreds of MB.
- **Each table is read back** by the analysis code that will use it before any is written.

## 4. E0's and T0's parts

| File | What |
|---|---|
| `planning.tsv` | every part's planning times in ascending n, as measured, less 0.1 s per spin (deviation 4's second report), and less the waits (entry 16), with the waits' ms |
| `piece-frequency.tsv` | per part and over all of them: how many of B3m's batches ran more than 2% from the part's preflight reference, first tries and re-runs apart (deviation 9's report); beside it, the tries that carried flag 2, first tries and re-runs apart, the batches still flagged on it, the pieces with no time because every batch stayed flagged, and the flags the part's pieces took (entry 15's report) |
| `choices.tsv` | B3m's and B4's choices that passed §4, as plan list lines: for E1's (T1's) list |
| `failed-checks.tsv` | the choices that did not pass, with their error and bound |
| `left-out.tsv` | per part: the pieces B3m asked about and the plans B4 timed, and what each left out for want of a time or of a plan (deviations 6, 9 and 14) |
| `plan-waits.tsv` | per part and kind of line (`piece`, `root`, `whole`), and over all parts: the timings, those with flag 4, the timings after which the plan was timed again for its host load and for want of a batch alone, the waits, their ms and those that reached 30 minutes, the plans whose counted timing had flag 4, and the part's rule: `entry 16`, or `none` before it (entry 16's report) |
| `parts.tsv` | eval mode: each length of the slot with its valid part's attempt, or why it has none |

- The spins are counted again from the ledger, one for each whole plan's probe and one before each
  of its batch tries, and must be `planning.tsv`'s.
- Pieces are counted in `piece` rows. Trees that B3m timed whole, at the root, have rows of their
  own (`root`). Rehearsed batches have no frequency and are left out.
- **Flag 2 is checked.** A part's pieces took flags 1, 2, 3 and 5 if its start record says so in
  `timer_piece_flags`, and flags 1, 3 and 5 if it has no such key: it ran before entry 15. Every
  timed try must then carry flag 2 exactly when its frequency is more than `frequency_tol` from the
  reference, or never. A try within 0.1 MHz of that edge, the ledger's rounding, is not judged. The
  rows over all parts say `mixed` when parts ran under both.
- **Entry 16 is checked** in a part whose start record has `timer_timings`; a part without it ran
  before entry 16, and its ledger and `planning.tsv` lack the columns. Each line must keep the rule:
  - a timed line has a host load, `NA` when unknown, which gives its flag 4 against
    `max_host_load` (the ledger writes it exactly), and says what it lacks as the timer writes it;
    a rehearsed line, or one with no plan, has no host load and is timed once;
  - a plan is timed again exactly when its timing had flag 4 or no batch and was not its last
    allowed (`timer_timings`);
  - its next timing is the next line, the same plan with the next number, after a wait that ended
    quiet, after at least `timer_quiet_windows` windows, or at `timer_wait_max_s`, and lasted at
    least its windows' `timer_wait_window_s`; a first timing has no wait, and the ledger may not end
    with a plan still to be timed again.
- The waits fall in B3m's planning and in B4's own: theirs must add up to the ledger's, B4's as
  written must be both, no other planner may have one, and none may be longer than its time.
- `planning.tsv` is read back by `fcp_outcomes`'s own parser before any file is written, as §3's
  tables are.
- Pieces left with no time are counted from the timing that counts, so a plan timed again after
  having no batch is not among them.

## 5. Eval mode

`fcp_read --eval SET` finds everything itself, and takes no directory or file. In this order:
1. **GitHub**: the tags, the records and their push times, as the launcher reads them
   ([eval.md](eval.md) §4).
2. **Blind.** The set's times are read only when its last slot has finished and every attempt is
   pushed ([eval.md](eval.md) §3). Until then the command stops, and has opened only the records
   that the launcher itself reads to judge an attempt.
3. **The sessions**: each slot's valid attempt, or every valid part of E0 or T0, from its record
   branch as GitHub has it. When a slot of S, E or T ended without one, the command says so with the
   reason and writes none of §3's tables, since each needs all three sessions.
4. **The inputs**: the plan list, B2_1's θ, the accuracy file and `builds.tsv`, each from the commit
   that a slot reads it from ([eval.md](eval.md) §5). Each start record must name the same SHA-256
   for them and for the binary, and the three sessions must share one plan list. E's and T's must
   have the B3m and B4 plans that E0 or T0 chose, as the launcher asks before it starts one
   ([eval.md](eval.md) §5).
5. **The checks of §2 and the tables of §3 or §4.** A length that the plan list lacks, or a gate
   planner it lacks at a length where the accuracy file passes its plan, is refused. A length where
   that file passes none of the six gate planners is in no S list, and is in `excluded.tsv`.

**When E0 or T0 ended early** (a part stopped other than under (d), or was pushed late), §3 calls
off what uses best_N, B3m, B4 or planning time, and nothing else:
- `--eval E0` writes no `planning.tsv` and no `choices.tsv`. The frequencies, the failed checks and
  what was left out come from its valid parts as usual.
- `--eval E` says so, and gives B3m and B4 the key `NA` in `plans.tsv`, from which `fcp_outcomes`
  knows what not to compute ([outcomes.md](outcomes.md) §2).

It prints counts and verdicts, never a time, and writes nothing unless everything fits. A message
that names a line of a file does so by its number.

## 6. Every attempt is reported

`docs/prereg.md` §3 has each void or stopped attempt reported beside its slot's result, with its
reason and with the statistics of §5 or §6 on the lengths it completed. `--eval` writes what that
needs.

**`attempts.tsv`** lists every attempt of the set:
- S, E and T: its outcome and reason, its counts for (b) and (c), how many lengths it completed, and
  in `statistics` where its statistics are.
- E0 and T0: its length, outcome and reason. A part has one length, which a void or stopped part did
  not complete, so it has no statistics.

**The tables of an attempt** carry its name: `S2-4.gate-times.tsv` and `S2-4.excluded.tsv` for
`fcp_gate`, `E1-7.times.tsv` and `E1-7.plans.tsv` for `fcp_outcomes`, and all four for a T slot.
They hold only the lengths that it completed.

**A reading: three sessions for one attempt.** §5 and §6 define their statistics on three sessions,
and an attempt is one. Settled on 20 Dec 2026, before any eval attempt:
- **It stands in its own slot's place**, with the sessions of the other two slots. So the held-out
  best of §6 still comes from the other two, and the attempt's numbers are beside those that its
  slot's session gives.
- **It also stands in for a slot that has no session.** `statistics` names the three, for example
  `S1-1 S2-2 S2-2`.
- **The sessions of a set that has a slot with none** are reported in the same way, since the set
  has no tables of its own.

**What such a report is worth.** It is descriptive, and no verdict in it is the study's:
- `fcp_gate` prints "gate pass" or "gate fail" for these tables too. The gate's verdict comes from
  `gate-times.tsv` alone, and without a session in each slot the gate does not pass.
- An attempt that stands in two places or three is compared with itself. Its best_N is then chosen
  partly on the times it is compared on, which makes regret too high and G too close to 0. The
  claims and the calibration count its rounds more than once.
- There is no `-written` table for it.

**An attempt that cannot be read** (its files do not agree with its ledger, or a write failed) has
the reason in `statistics`. It does not stop the rest. A session that cannot be read does.
