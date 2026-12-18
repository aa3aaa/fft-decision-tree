# The launcher

Status: **the fourth and fifth pieces of PR E of M4**. `fcp_launch` runs `fcp_slot`'s attempts
([slot.md](slot.md)) as `docs/prereg.md` §3 asks:
- it numbers each attempt from the records pushed so far;
- it pushes each attempt's start record before the attempt's timing starts, and the rest of its
  files when it ends;
- it runs E0's and T0's parts in ascending N, a void part again up to 3 attempts per length;
- its watchdog stops an attempt in which no batch ends for a set time, and rule (d)'s check
  judges an attempt with no end record from the system's reports (§3; the fifth piece).

For now it runs **rehearsals only** (§2, Rehearsals), on train lengths, as `fcp_slot` does. Eval
mode's rules for starting a slot are written and tested ([eval.md](eval.md)), but the launcher does
not use them yet (§8 below).

- Code: `bench/launch.hpp` and `bench/launch.cpp` (the logic, on injected hooks),
  `bench/launch_git.hpp` and `bench/launch_git.cpp` (the real hooks: `posix_spawn`, git's
  plumbing, and the system's reports), `bench/rule_d.hpp` and `bench/rule_d.cpp` (rule (d)'s
  readers and verdicts), and the tool `bench/launch_main.cpp`. `fcp_slot` gains `--handshake`,
  `--commit`, `--launcher-sha256`, `--heartbeat-fd` and `--watchdog-s` ([slot.md](slot.md) §1).
- Tests: `tests/launch_test.cpp` and `tests/rule_d_test.cpp` (`fcp_launch_tests`). They run the
  launcher on a fake `fcp_slot` and a fake remote. Then they run the real hooks on shell children
  (the handshake, heartbeats, the watchdog's stop and what it leaves alone), on made-up reports
  and boot records in a temporary directory,
  and git against a bare repository there. No test runs `fcp_slot`, reads the Mac's own reports
  or touches GitHub.

## 1. The command

```
fcp_launch --rehearsal --series NAME --slot S1 --list FILE --records DIR [--max-load15 X]
fcp_launch --rehearsal --series NAME --slot E0 --n N[,N...] --records DIR --estimate THETA0
           [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA] [--vdsp RULE] [--partial]
           [--time-limit-s S] [--max-load15 X]
fcp_launch --rehearsal --smoke [--series NAME] --slot ... --records DIR ...
fcp_launch --rehearsal --series NAME --push-record DIR
```

Each run also takes `--watchdog-s S` (default 3600; 120 to 86400), the watchdog's time (§3).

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
  `--commit`, `--launcher-sha256`, `--handshake`, `--following-part`, `--heartbeat-fd` and
  `--watchdog-s` itself, and refuses the first seven.
- `--remote` (default `origin`) and `--fcp-slot` (default: the `fcp_slot` next to `fcp_launch`).
- `--smoke` uses no git: it reads no records, commits nothing and pushes nothing. Attempts are
  numbered from 1, and `fcp_slot` runs its smoke (§9 of [slot.md](slot.md) for parts).
- `--push-record DIR` pushes one attempt's directory as it is. It is for an attempt whose files
  the run did not push (§5). The slot and attempt come from its `start.tsv`. A directory without
  one is not an attempt's, and is refused, as is one whose `launch.tsv` names another series or a
  smoke run. It reads the records first, and its push is tried as a run's are. A directory with
  no `launch.tsv` and no end record lost its launcher with it: rule (d)'s loss check runs first
  (§3), and a check that cannot be made refuses the push. A `rule-d.tsv` left by an earlier try
  whose push failed is kept, not checked again. While the start record's `fcp_slot` or launcher
  still runs (its pid, under that name), the push is refused.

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
    (`start_push_s`), `fcp_slot`'s exit (or the signal that ended it) and pid, and the start and
    end times of day;
  - the watchdog's time, whether it fired, the longest wait for a heartbeat
    (`largest_heartbeat_gap_s`) and the heartbeats heard;
  - rule (d)'s verdict and why (`rule_d`, `rule_d_why`), when its check ran.

  It holds no time from the attempt's timing. A heartbeat comes between batches, not from them.
- **`rule-d.tsv`**, when rule (d)'s check ran: the check, its verdict and why, its evidence, and
  any source it could not read. Each report is named by its file name only (the reports
  themselves hold paths, and stay on the Mac); a panic report whose name is not the system's own
  pattern (`panic-full-…`, `panic-base-…`), as older macOS's held the computer's name, is named
  "a panic report" with its time. Text from a report has its control characters replaced.
- **The start record** (`fcp_slot`'s `start.tsv`) holds the commit, the launcher's SHA-256,
  `handshake 1`, the heartbeat's descriptor, the watchdog's time, and `fcp_slot`'s pid and its
  parent's (§3, Start record).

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
     `fcp_slot` ended by SIGINT or SIGQUIT, which the system never sends: Ctrl-C or Ctrl-\\, or
     another process, did;
   - **unresolved:** rule (d)'s check could not say (below). A person reads `rule-d.tsv`.

   An attempt with no end record is judged in this order: the watchdog's stop is void under (d);
   SIGINT or SIGQUIT is stopped; an exit (a number, not a signal) is the harness's error, void
   under (d), with `fcp_slot-output.txt` as its error log; anything else takes rule (d)'s verdict.
5. **An attempt that did not start** pushes nothing. Its preflight failed, or `fcp_slot` refused,
   before the handshake. Its files stay in its local directory: `fcp_slot`'s output and
   `launch.tsv`'s times are the failed preflight's log (§3: "logged with its time and output").
   The run stops (exit 1).

From the start of an attempt until its files are pushed, the launcher and its git commands ignore
Ctrl-C and Ctrl-\\; `fcp_slot` does not. So either stops the attempt, the launcher still pushes
its files, and the attempt is judged stopped. The run then stops (exit 3). Between attempts,
Ctrl-C stops the launcher.

The start record's push is counted in a part's time: its time limit counts from the process's
start (reading 5 of [slot.md](slot.md) §9). `launch.tsv` keeps the push's duration, so the
rehearsal's report shows it beside the part's duration.

### The watchdog

Rule (d) voids an attempt the harness ended "by its watchdog (no batch ending within a time fixed
at `model-v1`)". The watchdog is the launcher's, outside `fcp_slot`, so it also stops a part that
hangs inside one call (reading 5 of [slot.md](slot.md) §9).
- **Heartbeats.** `fcp_slot` gets a pipe as descriptor 3 (`--heartbeat-fd 3`). Every batch ends
  with a ledger line; after one, at most once a second, `fcp_slot` writes one byte to the pipe.
  The pipe never blocks it: a full pipe drops the byte. In a wait for a quiet Mac (deviation 13)
  no batch ends, so each 30 s window of it writes one too. The watchdog's time is therefore never
  under 120 s, four windows.
- **The clock** runs on the Mac's uptime, which stops in sleep. It starts when `fcp_slot` starts
  and starts again when the launcher replies to the handshake, so the start record's push is not
  counted. Each heartbeat starts it again. A heartbeat is one per second at most, so the stop
  comes a second after `--watchdog-s` (its resolution).
- **What it leaves alone.** Before it stops `fcp_slot`, the launcher reads any heartbeat it has
  not read yet (it may have been busy, say, writing to a terminal that was paused). It does not
  stop an `fcp_slot` that a person stopped (Ctrl-Z, or SIGSTOP), and the clock starts again when
  the launcher itself is continued after a stop: neither is the harness's silence.
- **The stop.** With no heartbeat for `--watchdog-s` seconds, the launcher sends SIGABRT, so that
  macOS writes `fcp_slot`'s crash report with its stack (it stays on the Mac). If `fcp_slot` has
  not ended 10 s later, SIGKILL follows. `launch.tsv` records `watchdog fired`, which is the
  watchdog's error log, and the attempt is void under (d), unless it has an end record (it ended
  as the watchdog fired), when the end record judges it.
- **The longest wait.** Each attempt's longest wait for a heartbeat (from the start to the
  handshake, from the reply to the first heartbeat, between two, and from the last to the end)
  goes into `launch.tsv` and the rehearsal's report. The rehearsals' longest waits are what
  `model-v1` fixes the watchdog's time from. Until then, rehearsals use 3600 s.
- **After the end**, the launcher reads `fcp_slot`'s output for 2 s at most, so a process it left
  behind holding the pipes cannot keep the launcher waiting. The heartbeat's descriptor is
  `fcp_slot`'s alone: the commands it runs (`pmset`, `sysctl`) do not inherit it.

### Rule (d)'s check

Rule (d) voids an attempt that stopped "because the system stopped it (a kernel panic, a power,
battery or thermal shutdown, a restart for an update, or a memory kill, as the system log shows)",
or because the harness ended itself on an error. "A stop that a person or another process caused,
such as a signal whose crash report names another process as its sender, is not under (d)." The
check reads only what the system wrote; its verdict and evidence go into `launch.tsv` and
`rule-d.tsv`, and are pushed with the attempt.

**`fcp_slot` ended on a signal** (not SIGINT or SIGQUIT, not the watchdog's), with no end record.
The launcher is still running, so the Mac did not restart. It reads the kernel's memory-kill
line for `fcp_slot`'s pid (`memorystatus: … pid N [fcp_slot] (reason …)`) in the unified log of
the last five minutes, then looks for `fcp_slot`'s crash reports
(`~/Library/Logs/DiagnosticReports/fcp_slot-*.ips`) and the memory-kill reports
(`/Library/Logs/DiagnosticReports/JetsamEvent-*.ips`), both with `Retired/`, written since the
attempt started. The system writes reports a little after the process ends, so the launcher
looks every 2 s for up to 60 s after a crash signal (SIGSEGV, SIGBUS, SIGABRT and the like) and
20 s after any other.
- A crash report of its pid that names itself as the sender (its own crash, such as a bad access):
  the harness ended on its own error, with its crash report: **(d)**.
- A memory-kill report naming its pid and `fcp_slot`, or the kernel's line: a memory kill,
  **(d)**.
- A crash report that names another process as the sender: **stopped**.
- No report, after any other signal (SIGKILL, SIGTERM, SIGHUP): the system's reports and log do
  not show that the system stopped it, so **stopped**, if every source could be read; if one
  could not, **unresolved**.
- No report after a crash signal, or a report that names no sender: **unresolved**.

**The launcher ended with it** (no `launch.tsv` and no end record): `--push-record` runs the loss
check before it pushes, from the start record's `started_utc`, `pid`, `ppid` and `watchdog_s`,
and the attempt's local directory. The attempt's last sign of life is its files' newest change
(a ledger line is written at each batch's end). A restart or a panic more than the watchdog's
time plus 600 s after that is not blamed for the stop: **unresolved**.
- **A restart since the start**, from the boot and shutdown records the system keeps (`wtmp`, as
  `last reboot` shows them). The first boot after the start is the one read:
  - a panic report (`/Library/Logs/DiagnosticReports/*.panic`) whose own time falls between the
    start and that boot: a kernel panic, **(d)**;
  - else a shutdown record between the start and that boot (an orderly shutdown): **(d)** if
    `install.log` shows a new system version within an hour after the boot (a restart for an
    update), **stopped** if not (a person or another process shut it down);
  - else no shutdown record (the Mac lost power, ran out of battery, shut down for heat, or its
    power button was held down, which the records cannot tell apart): **unresolved**, with the
    kernel's reason for that shutdown (`kern.shutdownreason`) in the evidence when that boot is
    the current one.
- **No restart:** crash reports of `fcp_slot` or the launcher by their pids, and memory-kill
  reports naming either by pid and name, written from the start until the watchdog's time plus
  600 s after the last sign of life. `fcp_slot`'s report naming the launcher as the sender of
  SIGABRT is the watchdog's stop: **(d)**. Other reports are read as above. None: **stopped**,
  since a person or another process stopped the launcher, if every source could be read; if
  not, **unresolved**.

The system moves its reports to `Retired/` and later deletes them, so `--push-record` should run
soon after a stop.

## 4. E0's and T0's parts, and the other slots

**Parts** (§3, Slots) run in ascending N, one length each, from the records of the series'
branch:
- A length with a valid part on record is passed over.
- A length that has had its 3 attempts is passed over too. It gets no B3m or B4 plan.
- A length below one already on record is refused, unless that length is passed over: parts run
  in ascending N across launcher runs too.
- A length on record with only void parts, and attempts left, must be listed again: a void part is
  repeated.
- A part on record that stopped, or that is unresolved, refuses the whole run. A part that
  stops other than under (d) ends E0 (§3).
- A void part is run again at once, up to 3 attempts for its length. A retry is a following part
  of the run.
- Only the run's first part checks the load average; every later part gets `--following-part`.

**S, E and T slots** get one attempt per launcher run. The run is refused when the slot has its
session (a valid attempt), has stopped with none, has had its 3 attempts, or has an unresolved
attempt.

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
peak memory, largest ledger file and longest wait for a heartbeat, from its `end.tsv` and
`launch.tsv`. It prints nothing from an attempt whose files were not pushed. What eval mode may
show, and when, waits for eval mode.

## 7. Exit codes

| Exit | Meaning |
|---|---|
| 0 | every attempt it planned ran and was pushed (void parts repeated as §3 says) |
| 1 | an attempt did not start (`fcp_slot` stopped before its start record): the run stopped, and nothing of that attempt was pushed |
| 2 | a usage error, or a refusal: the checkout, the records, or the slot's state |
| 3 | an attempt stopped other than under (d) (Ctrl-C among them), or is unresolved: the run stopped |
| 4 | a push failed: the run stopped (push the files within 24 hours with `--push-record`) |

## 8. Not yet

- Eval mode, beyond the rules of [eval.md](eval.md):
  - the tags read from GitHub;
  - `builds.tsv` and every file read from the tagged commit;
  - the refusals of §2;
  - the branches `raw/<slot>` and the directories `results/raw/<slot>-<k>/`;
  - attempt numbers over the slot attempts;
  - what is shown when, under §3's blind rule.
- The watchdog's time for eval mode, fixed at `model-v1` from the rehearsals' longest waits, and at
  least 120 s.
- A way past an unresolved attempt other than a person's reading: eval mode's handling of one.
- A late push (more than 24 hours) ending a slot's retries.
- The report after a run that stopped: for rehearsals it shows every pushed part; eval mode must
  keep E0 blind until its last part (§3, Slots).

## 9. Readings for the author

Readings 1 to 17 were agreed by the author on 18 Dec 2026, as written here: 1 to 10 with the
launcher, 11 to 17 with the watchdog and rule (d)'s check.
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
11. **The watchdog lives in the launcher**, and a heartbeat is a ledger line: every batch ends
    with one, so "no batch ending" is no heartbeat. Time before the first batch (the preflight,
    the planning) and after the last counts too; the start record's push does not, and neither
    do sleep and time in which a person stopped `fcp_slot` or the launcher (Ctrl-Z).
12. **Rehearsals use 3600 s**, long enough not to stop a rehearsal that is only slow. Each
    attempt's longest wait is recorded, and `model-v1` fixes the time from them.
13. **The watchdog sends SIGABRT, then SIGKILL** 10 s later. SIGABRT has macOS write the crash
    report, whose stack shows where it hung; that report stays on the Mac. The attempt is void
    under (d) however `fcp_slot` then ends, unless it wrote its end record (it finished as the
    watchdog fired); `launch.tsv`'s `watchdog fired` is the error log.
14. **An exit with no end record is (d).** `fcp_slot` writes its end record on every way out after
    its start record, so an exit without one is its own error; `fcp_slot-output.txt` is its
    error log.
15. **"As the system log shows" includes the system's records**: crash, memory-kill and panic
    reports, the kernel's memory-kill lines in the unified log, the boot and shutdown records,
    and `install.log`. A signal other than SIGINT or SIGQUIT with no report of the system's is
    stopped, not (d), as no record shows the system stopped it; a crash signal with no report,
    or any check with a source it could not read, is unresolved. SIGQUIT (Ctrl-\\) is treated as
    SIGINT is.
16. **A restart without a shutdown record is unresolved.** The system's records do not tell a
    power, battery or thermal stop (d) from the power button held down (not d); macOS on this
    Mac wrote no "Previous shutdown cause" line for its last boot, and the kernel's shutdown
    reason has no documented meaning. A person reads the evidence, as for any unresolved
    attempt. A restart or panic long after the attempt's files last changed is unresolved too.
17. **A restart for an update** is an orderly shutdown after which `install.log` shows a new
    system version within an hour of the boot (softwareupdated's "Previous System Version" and
    "Current System Version" differ). An orderly shutdown without one is a person's or another
    process's: stopped.
