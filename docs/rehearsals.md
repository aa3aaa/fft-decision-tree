# The rehearsals

Status: **done**, from 21 to 26 Dec 2026 (§6). `docs/prereg.md` §2 asks for three before
`model-v1`: an S slot, E0 and E1, through the launcher ([launch.md](launch.md)), on train lengths.
This page says what each runs on, how long it should take, what it writes, what has run, and the two
limits that `model-v1` takes from them (§7).

## 1. What each one runs

| Rehearsal | Lengths | Candidates | Build |
|---|---|---|---|
| S1 | all 160 train lengths | B1′-fit_1 to 3, B2_1 to 3 and the twin | 1 |
| E0 | the nine of `docs/prereg.md` §2 | B3m's pieces and B4's plans, and every planner's planning | 1 |
| E1 | 16 train lengths (§2 below) | all of E1's: ten planners, 64 audit plans, vDSP, B3m and B4 where E0 planned, and the twin | 1 |

The fitted planners take the six fits of [fit.md](fit.md) §6, `results/dev/stage-b-fits/`. E0 and E1
also take vDSP's entry-point rule, so its session ([vdsp.md](vdsp.md) §4) comes first.

Order: the vDSP rule's session, S1, E0, E1. S1 needs neither of the others.

The **null control** of `docs/prereg.md` §5 is a session of its own, not a rehearsal, though it runs
as one of S1: all 160 train lengths, B2_1 to 3, a second copy of each, and the twin
([gate.md](gate.md) §6). `model-v1` needs it too. It can run at any point.

## 2. The plan lists

- **S1:** `results/dev/rehearsal-lists/s1.tsv`, made by

  ```
  fcp_slotlist --slot S1 --rehearsal --out results/dev/rehearsal-lists/s1.tsv \
      --lengths TRAIN --b1fit_1 results/dev/stage-b-fits/b1fit_1.txt ... \
      --b2_3 results/dev/stage-b-fits/b2_3.txt
  ```

  where `TRAIN` holds the 160 train lengths of `results/prereg/lengths.tsv`, one a line. Every
  planner has a plan at every length: 960 lines, 353 distinct plans. Plans with the same bytes are
  timed once, so with the twin a length has 3.2 candidates on average.
- **E1's lengths:** `results/dev/rehearsal-lists/e1-lengths.txt`, every tenth train length in
  ascending order, from the 9th. The author fixed the number, 16, on 7 Dec; the prereg fixes lengths
  for E0 only. They were chosen from the table of lengths, before any rehearsal. Of the ten places a
  tenth could start from, this one has:
  - four lengths in each size band, so void rule (c) is worked out on every band;
  - all six classes;
  - 16384, which vDSP takes by either entry point;
  - 465761 and 966056, two of E0's nine, so that B3m's and B4's plans go from E0 into E1's list as
    they will in the real slots.
- **E1's list** can only be made once the vDSP rule and E0's choices are known. It is
  `fcp_slotlist`'s for these lengths, with the lines of `choices.tsv` (`fcp_read --parts`,
  [reader.md](reader.md) §4) at 465761 and 966056 added. Made without those lines, it has 1 031:
  the ten planners' at every length, 870 of the 1 024 audit plans (the others have no plan, as
  their notes say), and vDSP's at 16384. The list that ran is `results/dev/rehearsal-lists/e1.tsv`,
  whose SHA-256 is the one in E1-12's start record.

- **The null control's:** `results/dev/rehearsal-lists/null-control.tsv`, B2_1 to 3's lines of S1's
  list, each twice: 960 lines. The 160 lengths have 174 distinct plans of B2's, so with the copies
  and the twin a length has 5.1 candidates on average.

## 3. How long

| Session | Expected hours | From |
|---|---|---|
| vDSP's rule | 0.1 | 16 plans, 11 rounds |
| S1 | 0.8 | Stage B's batch times at the same lengths, 31 rounds |
| Null control | 1.0 | as S1 |
| E0 | 31 | below |
| E1 | 1.1 | as S1; over all 160 train lengths it would be about 13 |

**E0, length by length.** "Timing" is each piece's probe and three batches, each after an untimed
call, at the times θ0 predicts. "Set-up" is the rest of the work on a piece: building its plan,
writing its file, and reading, loading and filling its buffers four times. It was measured on one
piece in 997, with no transform run.

| N | Pieces | Timing (h) | Set-up (h) | Both (h) |
|---|---|---|---|---|
| 216091 | 167 301 | 0.33 | 0.16 | 0.5 |
| 404213 | 327 851 | 1.22 | 0.53 | 1.7 |
| 437401 | 274 457 | 1.05 | 0.52 | 1.6 |
| 465761 | 525 071 | 2.27 | 0.99 | 3.3 |
| 516698 | 525 417 | 2.66 | 1.09 | 3.7 |
| 555179 | 279 245 | 1.51 | 0.73 | 2.2 |
| 604801 | 685 656 | 3.04 | 1.34 | 4.4 |
| 785033 | 247 759 | 1.76 | 0.73 | 2.5 |
| 966056 | 772 537 | 6.71 | 2.94 | 9.7 |
| all nine | 3 805 294 | 20.5 | 9.0 | 29.6 |

- Planning adds 0.7 hours over the nine. Each planner plans four times, and one call of a fitted
  planner takes from 4 s at 216091 to 21 s at 966056.
- B4's plans whole add minutes: at most 603 plans at a length, each with four spins of 0.1 s.
- Re-runs are not counted.
- **A part is one attempt and cannot be carried on**, so 966056 needs about ten quiet hours in a
  row.
- **The real E0 is about as large per length.** The 160 train lengths, which share the 158 test-A
  lengths' design, have 9.9 million pieces and 26.8 hours of timing by the same count. With the
  set-up in the same proportion that is nearly 40 hours, in parts of up to about ten. Each part
  that voids under (d) is timed again.

## 4. What E0 writes

- **Plan files.** `docs/prereg.md` §3 keeps each blob in a file, read before each of its batches.
  Until 20 Dec a part kept every file to its end: 76 GB at 216091 and 1.2 TB at 966056, on a disk
  of 251 GB. Each file now goes after its plan's last batch, so a part has one at a time.
- **The SSD.** The files of the nine parts still come to 4.0 TB, and macOS writes each one to the
  disk even when it is removed at once: 2.0 GB written and removed moved the disk's own counter by
  2.0 GB, for files of 1 to 30 MB. So the rehearsal sets `TMPDIR`, where the files go, to a
  512 MB RAM disk for E0's run: 4 GB written there moved the counter by 1 MB. Either way the
  batches read their bytes from memory, since a file just written is still cached.
- **The ledger.** One line for each piece, about 240 bytes: 0.9 GB over the nine, in files below
  50 MB, and about 0.16 GB compressed as git keeps and pushes it.

## 5. Running them

Each is one launcher run, or for E0 as many as it takes, since a length with a valid part on record
is passed over ([launch.md](launch.md) §4):

```
fcp_launch --rehearsal --series r1 --slot S1 --list results/dev/rehearsal-lists/s1.tsv \
    --records DIR --max-load15 1.5
fcp_launch --rehearsal --series r1 --slot E0 --n N[,N...] --records DIR \
    --estimate results/dev/stage-a-prior/theta0.txt [the six θ files] --vdsp RULE --max-load15 1.5
fcp_launch --rehearsal --series r1 --slot E1 --list E1-LIST --records DIR --max-load15 1.5
```

- `--max-load15 1.5`, not the tool's 1.00, as in Stage A and B: this Mac idles above 1.00
  ([stage-a.md](stage-a.md)).
- An attempt that a person stops ends its slot in that series. What is left then runs in a new
  series, `r2`.

## 6. What has run

The first night, 21 Dec 2026, ran these one after the other. The launcher's sessions all ran on one
build of commit 5fa3608.

| Session | Attempt | Hours | Expected | What it did |
|---|---|---|---|---|
| vDSP's rule | - | 0.5 | 0.1 | gives the DFT routine ([vdsp.md](vdsp.md) §4) |
| S1 | `r1` S1-1 | 1.1 | 0.8 | valid: all 160 lengths, 21 493 batches, none still flagged |
| Null control | `null1` S1-2 | 1.3 | 1.0 | valid: all 160 lengths, 30 920 batches, 3 still flagged; none of the nine conditions passes ([gate.md](gate.md) §6) |
| E0, 216091 | `r1` E0-3 | 0.6 | 0.5 | valid: 167 289 pieces, none without a time |
| E0, 404213 | `r1` E0-4 | 2.1 | 1.7 | valid: 327 841 pieces, none without a time |

- **Where they are.** The launcher pushed each start record before the timing and the files after
  it, to the branches `rehearsal/r1/S1`, `rehearsal/null1/S1`, `rehearsal/r1/E0` and
  `rehearsal/r1/E1`. All four are merged, unchanged: every attempt on this page has its directory
  under `results/prereg/rehearsal/`. E0's nine parts are nearly all of the 1.0 GB there.
- **The waits.** S1 lost four lengths to round flags, waited 0.4 h in all for a quiet Mac, and timed
  them again (deviation 13). The null control did so for two lengths, and vDSP's session for one.
- **E0's two parts ran before entries 15 and 16** of the deviation log. Their pieces took no flag 2,
  and no plan was timed again for the host's load. The part at 404213 is what led to both.

The second night, 22 Dec, started nothing: the load average never fell below 1.5. The third, 23 Dec,
ran on commit 69ec360, with entries 15 and 16 of the deviation log in:

| Session | Attempt | Hours | Expected | What it did |
|---|---|---|---|---|
| E0, 437401 | `r1` E0-5 | 2.6 | 1.6 | valid: 274 445 pieces, none without a time; 0.8 h of it was waits |
| E0, 465761 | `r1` E0-6 | - | 3.3 | did not start: the preflight found the battery giving 11 mA |

- **Entry 16's first night.** 195 244 pieces were timed; the rest hold a test length and are only
  rehearsed. 384 of them were timed again, 376 for host load and 8 for a batch whose every try was
  flagged, and so was 1 of 23 whole plans, for load. Of the 385 waits, none lasted the full 30
  minutes.
- **Entry 15's first night.** Flag 2 was on 0.24% of the pieces' first tries. 321 batches stayed
  flagged, and no piece was left without a time.
- **The battery.** The charger gave 35 W at the start and 17 W at the end, less than the Mac used.
  It must charge nothing else during a run.

The fourth ran from the evening of 23 Dec to the next midday, on the same build:

| Session | Attempt | Hours | Expected | What it did |
|---|---|---|---|---|
| E0, 465761 | `r1` E0-6.2 | 8.8 | 3.3 | valid: 525 057 pieces, none without a time; 4.7 h of it was waits |
| E0, 516698 | `r1` E0-7 | 8.3 | 3.7 | valid: 525 417 pieces, none without a time; 3.5 h of it was waits |

- **The waits took most of the extra time.** 1 737 pieces and plans were timed again at 465761 and
  755 at 516698, each after one wait, and 3 of the waits lasted the full 30 minutes. Without the
  waits the two took 1.2 and 1.3 times what section 3 expects. At 516698 there were 1.2 hours of
  waits per hour of work until 09:38, and 0.3 after it.
- **B4 filled the memory at 516698.** It kept two copies of each of its 603 whole plans until the
  length ended, 20 GB on a machine with 16. macOS paged: flag 5 caught it in 13 of the 1 954
  batches of whole plans, which ran again as the flag has it, and the part is valid. B4 now keeps
  each plan's tree and its time ([planners/b4.md](planners/b4.md) §1), and makes the same choices.

The fifth, 25 Dec, started at 01:51 on commit 4b6d7f6, with B4's smaller memory in, and ran until
17:32:

| Session | Attempt | Hours | Expected | What it did |
|---|---|---|---|---|
| E0, 555179 | `r1` E0-8 | 3.1 | 2.2 | valid: 279 245 pieces, none without a time; 0.3 h of it was waits |
| E0, 604801 | `r1` E0-9 | 8.5 | 4.4 | valid: 685 644 pieces, none without a time; 2.9 h of it was waits |
| E0, 785033 | `r1` E0-10 | 3.8 | 2.5 | valid: 247 745 pieces, none without a time; 0.4 h of it was waits |

- **The waits were shorter**: 0.3 hours per hour of work over the three, against 0.9 the night
  before. 903 pieces and plans were timed again, and 2 of the waits lasted the full 30 minutes.
- **The memory held.** The largest peak was 2.4 GB, at 785033, and flag 5 marked 15 of the 2.9
  million batches.
- **The clock fell more often.** Flag 2 was on 2.8%, 6.5% and 8.9% of the pieces' first tries, and
  re-runs took most of them back: 0.4%, 0.8% and 0.6% of the batches stayed flagged on it. Without
  the waits the three took 1.2, 1.3 and 1.4 times what section 3 expects.
- **Heat is the likelier cause this time, but was not tested.** At 785033 pieces with and without
  the flag had the same host load, 0.08 of a core. The flag was on 1% of the first tries in the
  part's first tenth and 9% to 13% from the fourth on. At 604801 it was on 0% to 6% in the first
  half and 7% to 12% in the second. Entry 15 of the deviation log names both causes. The Mac has no
  fan.
- **The longest wait for a heartbeat** was 363 s, at 555179, against the watchdog's 3 600.

The last run, on the same build, went from the evening of 25 Dec to the next afternoon:

| Session | Attempt | Hours | Expected | What it did |
|---|---|---|---|---|
| E0, 966056 | `r1` E0-11 | 16.3 | 9.7 | valid: 772 537 pieces, one without a time; 3.8 h of it was waits |
| E1 | `r1` E1-12 | 1.2 | 1.1 | valid: all 16 lengths, 29 955 batches, 63 still flagged |

- **The charger came out during 966056**, between 21:07 and 21:23. The part ran on the battery until
  it was at 1%, macOS put the Mac to sleep from 02:51 to 07:52, and on the charger the part went on
  by itself. Its hours leave the sleep out, as the harness's clocks stop in sleep. The part is
  valid: rule (d) voids one that the system stops, and entry 5 lets a session go on when the
  battery leaves the condition.
- **Its battery report does not show this.** A part reads the battery before its length and at its
  end, and both reads were in condition, so the report says all of them were. The times above come
  from macOS's own power log. From entry 17 on, a part also reads the battery about once a minute
  while it runs, and its end record says how long the Mac slept.
- **The timings on the battery look no worse.** Flag 2 was on 3% to 5% of the first tries in the
  stretch on the battery, 2% to 14% before it, and 19% in the part's last tenth, on the charger in
  the afternoon. 2.0% of the part's batches stayed flagged on it, the most of any part.
- **One piece has no time**, the first in the nine parts: a radix-18 twiddle pass. In its last two
  timings every try ran at 3.77 to 3.94 GHz, under flag 2's limit of 3.97. Every candidate that
  needs it was left out, as entry 9 says. Both B3m and B4 have a plan.
- **E1 lost 63 of its 979 candidates**, 42 of 50 at 465761 and 21 of 30 at 966056, and none
  elsewhere. All are random plans of the audit, most by a context switch in every try of one batch,
  as entry 12 expects of calls this long. Every planner's plan kept its time at all 16 lengths.

**All of E0's nine parts** took 54 hours: 37.6 of work, 1.2 times what section 3 expects with the
planning, and 16.5 of waits. At these rates the real E0 is about 50 hours of work, and about 70 with
its waits. The longest wait for a heartbeat in any part is 363 s, and the longest part 16.3 hours.
Nothing is left to rehearse.

## 7. The two limits `model-v1` fixes

Agreed by the author on 26 Dec 2026, for `fcp_freeze args` ([freeze.md](freeze.md) §2):

| Limit | Value | The most a rehearsal took |
|---|---|---|
| the watchdog's time, `--watchdog-s` | 3600 s | 363 s, at 555179 |
| the time limit of one E0 or T0 part, `--time-limit-s` | 172800 s, 48 hours awake | 16.3 hours, at 966056 |

Test lengths go up to 1046849, past the largest rehearsed. No fitted planner may run on one before
step 1, so they were judged by unlisted lengths of the same class and of like factors and size: two
for each test length from 400000 up, and 248 above 800000 to see how far a class goes. Nothing was
timed but the planners' own calls.

**The watchdog.**
- In each of the nine parts the longest wait for a heartbeat was the planners' calls, before the
  first piece. One planner's call took at most 1.13 times as long at 32 of the unlisted lengths as
  at 555179, so about 410 s is expected.
- In eval mode the check of every plan comes first, and it gives a heartbeat after each call.
- A lower time would save at most an hour when something hangs. One that is too low would stop the
  same length each time, and after three attempts the length has no B3m or B4 plan.

**The time limit.**

| Part | Work (h) | With waits (h) |
|---|---|---|
| 966056, as rehearsed | 12.6 | 16.3 |
| the heaviest test length, 1046849, as estimated | 11 | 23 |
| the heaviest of 90 random `prime_rough` lengths above 800000 | 15 | 33 |

- **Work** was 1.75 to 1.92 times the hours that θ0 predicts for the pieces, at all nine lengths.
  The estimates take 1.92, and 3% more for the re-runs of the pieces that a rehearsal does not time.
  The two lengths like 1046849 differ by more than a factor of two, and the larger was taken.
- **Waits** were from none to 1.18 times the work, at 465761. The estimates take 1.18.
- A part past the limit is void, and all its hours are lost. A limit that is too high costs time
  only when the Mac never goes quiet. So it is well above the largest estimate.
