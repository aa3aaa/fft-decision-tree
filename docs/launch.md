# The launcher

Status: **the fourth piece of PR E of M4**. `fcp_launch` runs `fcp_slot`'s attempts
([slot.md](slot.md)) as `docs/prereg.md` §3 asks:
- it numbers each attempt from the records pushed so far;
- it pushes each attempt's start record before the attempt's timing starts, and the rest of its
  files when it ends;
- it runs E0's and T0's parts in ascending N, a void part again up to 3 attempts per length.

For now it runs **rehearsals only** (§2, Rehearsals), on train lengths, as `fcp_slot` does. Eval
mode is still to come (§8 below): its tags and `builds.tsv`, its refusals, and the `raw/<slot>`
branches of decision E2.

- Code: `bench/launch.hpp` and `bench/launch.cpp` (the logic, on injected hooks),
  `bench/launch_git.hpp` and `bench/launch_git.cpp` (the real hooks: `posix_spawn` and git's
  plumbing), and the tool `bench/launch_main.cpp`. `fcp_slot` gains `--handshake`, `--commit` and
  `--launcher-sha256` ([slot.md](slot.md) §4).
- Tests: `tests/launch_test.cpp` (`fcp_launch_tests`). They run the launcher on a fake `fcp_slot`
  and a fake remote. Then they run the real hooks on a shell child with the handshake, and git
  against a bare repository in a temporary directory. No test runs `fcp_slot` or touches GitHub.

## 1. The command

```
fcp_launch --rehearsal --series NAME --slot S1 --list FILE --records DIR [--max-load15 X]
fcp_launch --rehearsal --series NAME --slot E0 --n N[,N...] --records DIR --estimate THETA0
           [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA] [--vdsp RULE] [--partial]
           [--time-limit-s S] [--max-load15 X]
fcp_launch --rehearsal --smoke [--series NAME] --slot ... --records DIR ...
fcp_launch --rehearsal --series NAME --push-record DIR
```

- Run it from the checkout whose commit the records name. Its tracked files must be unchanged;
  untracked files, such as `build/`, do not count. Its commit must be on the remote already (as
  last fetched), since a new record branch would publish it.
- `--series` names a rehearsal: 1 to 16 of `a`–`z`, `0`–`9` and `-`. Its records go to the
  remote's branch `rehearsal/NAME/<slot>`.
- `--records` is an existing directory outside the checkout (one inside is refused). Each
  attempt's files are written there first, in `<slot>-<k>`, then committed from there.
- `--n` lists E0's or T0's lengths; the launcher sorts them.
- The rest are `fcp_slot`'s own options, passed on as they are: `--list` for S, E and T slots,
  the part options for E0 and T0, and `--max-load15`. The launcher sets `--attempt`, `--out`,
  `--commit`, `--launcher-sha256`, `--handshake` and `--following-part` itself, and refuses them.
- `--remote` (default `origin`) and `--fcp-slot` (default: the `fcp_slot` next to `fcp_launch`).
- `--smoke` uses no git: it reads no records, commits nothing and pushes nothing. Attempts are
  numbered from 1, and `fcp_slot` runs its smoke (§9 of [slot.md](slot.md) for parts).
- `--push-record DIR` pushes one attempt's directory as it is. It is for an attempt whose files
  the run did not push (§5). The slot and attempt come from its `start.tsv`. A directory without
  one is not an attempt's, and is refused, as is one whose `launch.tsv` names another series or a
  smoke run. It reads the records first, and its push is tried as a run's are.

**E0's rehearsal** (§2) is one launcher run on the three largest train lengths of
`prime_smooth`, `prime_rough` and `large_pf`:

```
fcp_launch --rehearsal --series e0r1 --slot E0 \
  --n 216091,437401,604801,404213,465761,785033,516698,555179,966056 \
  --records DIR --estimate results/dev/stage-a-prior/theta0.txt [θ files and --vdsp]
```

## 2. Records

- **A branch per slot and series:** `rehearsal/<series>/<slot>` on the remote. Its first commit's
  parent is the commit the launcher runs from; each later commit's parent is the branch's tip.
- **A directory per attempt:** `results/prereg/rehearsal/<series>/<slot>-<k>/`, where rehearsal
  ledgers live (§2). It holds `fcp_slot`'s files and the launcher's own two: `launch.tsv`, and
  `fcp_slot-output.txt` with every line `fcp_slot` printed, on stdout or stderr.
- **Reading the records.** Before it starts, the launcher fetches every `rehearsal/*` branch. Each
  attempt's directory is read from its own branch. A series merged into `main` and its branches
  deleted is read from the commit the launcher runs from. A directory found only on another
  branch (one cut from a `main` that held it) still counts for the numbers.
- **Attempt numbers.** The next attempt is one more than the largest number on record, over all
  series and slots, so numbers are never reused. A number whose attempt did not start (§3) is used
  again by the next try.
- **`launch.tsv`**, written when the attempt has ended, holds:
  - the mode, series, branch and directory;
  - the slot, attempt and n;
  - whether it was a following part;
  - the commit, the launcher's SHA-256 and `fcp_slot`'s path;
  - whether the handshake was reached, the start record's push commit and how long that push took
    (`start_push_s`), `fcp_slot`'s exit (or the signal that ended it), and the start and end
    times of day.

  It holds no time from the attempt's timing.
- **The start record** (`fcp_slot`'s `start.tsv`) holds the commit, the launcher's SHA-256 and
  `handshake 1` (§3, Start record).

## 3. An attempt

1. **A new local directory**, `<records>/<slot>-<k>`. If an earlier try of the same number left
   one, the launcher uses `<slot>-<k>.2`, `.3`, and so on.
2. **`fcp_slot` starts** with the slot, attempt, directory, commit, the launcher's SHA-256,
   `--handshake` and the options passed on. For a part it adds `--n`, and `--following-part` for
   every part after the run's first. Its lines are shown as they come: progress and counts only.
3. **The handshake.** Once its start record is written, `fcp_slot` prints a fixed line
   (`slot::kStartReadyLine`) and waits on its stdin. The launcher commits the directory's files and
   pushes them (§5), then replies `pushed`. Only then does the timing start. If the push fails,
   it replies `stop`, and `fcp_slot` stops before any timing (exit 4). The attempt has its start
   record, so it is an attempt: the harness ended it on its own error, which is (d).
4. **When `fcp_slot` ends**, the launcher writes `launch.tsv` and `fcp_slot-output.txt`, and pushes
   the directory again, all its files. Then it judges the attempt from its files:
   - **valid:** it ended, and is not void;
   - **void under (d):** a part with `void_d yes`, or any attempt with exit 3 (the harness's own
     error, such as a file it could not write) or exit 4 (its start record not pushed);
   - **void under (b) or (c):** an S, E or T attempt with `void_b_or_c 1`;
   - **stopped:** it ended early for another reason, so its slot ends there. This includes
     `fcp_slot` ended by SIGINT, which the system never sends: Ctrl-C, or another process, did;
   - **no end record:** `fcp_slot` was ended by another signal. Whether that is (d) needs the
     system log, which the launcher does not read yet (§8).
5. **An attempt that did not start** pushes nothing. Its preflight failed, or `fcp_slot` refused,
   before the handshake. Its files stay in its local directory: `fcp_slot`'s output and
   `launch.tsv`'s times are the failed preflight's log (§3: "logged with its time and output").
   The run stops (exit 1).

From the start of an attempt until its files are pushed, the launcher and its git commands ignore
Ctrl-C; `fcp_slot` does not. So Ctrl-C stops the attempt, the launcher still pushes its files,
and the attempt is judged stopped. The run then stops (exit 3). Between attempts, Ctrl-C stops the
launcher.

The start record's push is counted in a part's time: its time limit counts from the process's
start (reading 5 of [slot.md](slot.md) §9). `launch.tsv` keeps the push's duration, so the
rehearsal's report shows it beside the part's duration.

## 4. E0's and T0's parts, and the other slots

**Parts** (§3, Slots) run in ascending N, one length each, from the records of the series'
branch:
- A length with a valid part on record is passed over.
- A length that has had its 3 attempts is passed over too. It gets no B3m or B4 plan.
- A length below one already on record is refused, unless that length is passed over: parts run
  in ascending N across launcher runs too.
- A length on record with only void parts, and attempts left, must be listed again: a void part is
  repeated.
- A part on record that stopped, or that has no end record, refuses the whole run. A part that
  stops other than under (d) ends E0 (§3).
- A void part is run again at once, up to 3 attempts for its length. A retry is a following part
  of the run.
- Only the run's first part checks the load average; every later part gets `--following-part`.

**S, E and T slots** get one attempt per launcher run. The run is refused when the slot has its
session (a valid attempt), has stopped with none, has had its 3 attempts, or has an attempt with
no end record.

## 5. Pushes

- **No working tree is touched.** A record commit is built in a temporary index from its parent,
  plus the directory's record files under `results/prereg/rehearsal/<series>/<slot>-<k>/`.
  `git commit-tree` commits it, and `git push` sends it fast-forward only, never forced.
  Afterwards the launcher keeps the pushed commit in a local ref under `refs/fcp/`, which the next
  push builds on. If someone else moved the branch, the push fails until the records are read
  again.
- **Record files only:** `fcp_slot`'s `.tsv` files and `fcp_slot-output.txt`. Names that start
  with a dot, such as Finder's `.DS_Store`, are left out. Any other file stops the push until it
  is moved out of the directory.
- **Never over another attempt.** If the attempt's directory is on the branch already, it must hold
  the same start record: the same attempt, pushed before. Otherwise the push is refused.
- **A push git calls failed** may have reached the remote all the same. The next try asks the
  remote (`git ls-remote`): if the branch's tip is that commit, it is kept, and files already
  there are not committed again.
- **Provenance.** A plumbing commit skips the pre-commit hook. So the launcher runs
  `tools/check_provenance.sh` itself, on an index that holds only the attempt's files, with the
  commit's identity. The parent's tree was checked when it was committed. A refusal stops the
  push.
- **Identity.** The records are public, so the launcher refuses a checkout whose commits' author
  or committer, as git resolves them, has no GitHub noreply address.
- **Retries.** A failed push is tried 3 times, 30 s apart.
  - At the start record, a failure means nothing is timed: the attempt is void under (d), and its
    files are pushed when it ends.
  - At the end, a failure stops the run (exit 4). The launcher prints the `--push-record` command,
    since the files must be pushed within 24 hours (§3, Ledger).
- **CI.** Each push to a record branch runs CI's Linux jobs there, as any branch push does. A
  later push cancels an earlier run on the same branch. A record branch is merged into `main` by
  a pull request, so the rehearsal ledgers reach the `model-v1` tree (§2).

## 6. Blind

The launcher shows `fcp_slot`'s lines, which hold progress and counts only, and its own lines:
attempt numbers, outcomes and pushes. Once every attempt of the run is pushed, it prints the
rehearsal's report (§2, Rehearsals): each attempt's wall time (with its start push's share),
peak memory and largest ledger file, from its `end.tsv` and `launch.tsv`. It prints nothing from an attempt whose files were not pushed. What
eval mode may show, and when, waits for eval mode.

## 7. Exit codes

| Exit | Meaning |
|---|---|
| 0 | every attempt it planned ran and was pushed (void parts repeated as §3 says) |
| 1 | an attempt did not start (`fcp_slot` stopped before its start record): the run stopped, and nothing of that attempt was pushed |
| 2 | a usage error, or a refusal: the checkout, the records, or the slot's state |
| 3 | an attempt stopped other than under (d) (Ctrl-C among them), or has no end record: the run stopped |
| 4 | a push failed: the run stopped (push the files within 24 hours with `--push-record`) |

## 8. Not yet

- Eval mode:
  - the tags read from GitHub;
  - `builds.tsv` and every file read from the tagged commit;
  - the refusals of §2;
  - the branches `raw/<slot>` and the directories `results/raw/<slot>-<k>/`;
  - attempt numbers over the slot attempts;
  - what is shown when, under §3's blind rule.
- Rule (d)'s check of the system log, for an attempt with no end record, and the watchdog.
- A late push (more than 24 hours) ending a slot's retries.
- The report after a run that stopped: for rehearsals it shows every pushed part; eval mode must
  keep E0 blind until its last part (§3, Slots).

## 9. Readings for the author

These are the tool's picks, not yet agreed; each can change before `model-v1`.
1. **Rehearsal records** go to `rehearsal/<series>/<slot>` under
   `results/prereg/rehearsal/<series>/<slot>-<k>/`. A series keeps one rehearsal's slot state
   apart from another's, so a rehearsal that stopped does not block the next, and merging one
   series into `main` cannot mix its directories with another's.
2. **Rehearsal attempts are numbered** over every rehearsal branch, apart from the slots'
   attempts. A number is used once, whatever its series.
3. **A void part is repeated at once**, in the same run and without a load check. A void S, E or T
   attempt waits for the next launcher run, so the author chooses when its hours start.
4. **A failed preflight is logged locally**, in its directory, and not pushed: it is not an
   attempt, and it may be repeated at once.
5. **An attempt with no end record blocks its slot** until rule (d)'s check exists, rather than
   being judged by hand.
6. **The provenance check** covers the attempt's files and the commit's identity, not the parent's
   tree. **A noreply address** is required on top of it.
7. **Ctrl-C stops the attempt, not the launcher**, so the attempt's files are still pushed. An
   attempt ended by SIGINT is stopped, not void: the system never sends SIGINT, so a person or
   another process stopped it (rule (d)'s last sentence).
8. **A start record that could not be pushed** makes a void (d) attempt, not a failed preflight:
   the start record exists, and the harness ended the attempt on its own error. It counts
   towards the slot's 3 attempts, and its files are pushed like any attempt's.
9. **Exit 3 of a part** is (d) even when its `void.tsv` says `void_d no`: `fcp_slot` writes
   `void.tsv` before it finds that a file could not be written, which is the harness's error.
10. **The start push counts in a part's time**, as the time limit counts from the process's start
    (agreed reading 5 of [slot.md](slot.md) §9); `launch.tsv` keeps the push's duration.
