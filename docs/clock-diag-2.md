# Clock diagnostic 2: the A/A's procedure under a battery condition

This diagnostic decides the one change that deviation 4 still allows before the last fresh A/A,
m1-aa-7. Deviation 4 says a diagnostic is not scored. This page fixes the diagnostic before any of
its passes runs: what it runs, which passes count, and how they are read.

Status: **it ran on the night of 30 Nov to 1 Dec 2026** (`results/dev/clock-diag-2`). Both idle
passes were valid and lost no top-band length to flag 2. No charging pass could run, so the reading
is `battery_rule_unconfirmed`: the battery rule was taken, and the cause is not shown. Both passes
ran on the 17 W adapter, though this page asks for 35 W. Entry 5 of
[prereg-deviations.md](prereg-deviations.md) has the details and the change. The rest of this page
is as it was fixed before the passes.

## Why
The sixth A/A run, `results/dev/m1-aa-6`, failed coverage with 55 of its 69 lengths present.
- **Flag 2.** 10 of the 17 top-band lengths (n ≥ 65536) were lost to flag 2. Each is a long
  (0.84 to 3.97 ms), high-IPC (3.8 to 6.3) single call, and they ran 2% to 7% below the 4.415 GHz
  reference.
- **Time in the run.** The loss set in about 2 minutes into the run. The first heavy length
  (420175, 1.3 min) held at a median 0.986 of the reference. Every later length that was long
  and high-IPC ran at 0.93 to 0.98.
- **Flag 4.** 4 lengths were lost to rounds whose four tries all carried flag 4 (host load).
- **Battery.** At the preflight the battery was charging at +2495 mA on the 35 W adapter, in the
  evening.

`results/dev/clock-diag-1` held 663552 within 2% under the same batch steps, at night, with the
battery not charging (0 mA throughout). The two sessions also differ in time of day, heat, binary
and schedule, and `fcp_aa` records none of battery current, temperature or adapter power. So the
cause is not identified.

## What runs
`fcp_clockdiag2` (`bench/clockdiag2.hpp`) runs `fcp_aa`'s procedure, step for step, through the
same harness functions: `run_sentinel_preflight`, `probe_after_pause` and `run_length`, with
`session_config{}` as deviation 4 left it. It runs the 69 train lengths in the order A/A runs 3 to
6 timed them, which is `fcp_aa`'s shuffle with its default seed, so each pass follows the A/A's
own timeline of about 16 minutes. It differs from `fcp_aa` in these ways only:
- **Its own seed** ('FCPCLKD2'): buffer offsets and each round's plan and twin order differ from
  the A/A's. m1-aa-6 showed no effect of either.
- **No shuffle draw.** The order is compiled in; a test pins it to `fcp_aa`'s shuffle.
- **A battery gate.** It is checked after the preflight, before any file is created or any batch
  is timed.
- **Battery reads between lengths.** There is one read of the battery and adapter before each
  length and one at the end, on the bench thread, outside `run_length`. Each takes 0.2 to 0.9 ms.
  None falls inside a round.
- **Per-CPU samples.** At each of `run_length`'s own CPU samples, it keeps the per-CPU ticks and
  the time. It makes the same single `host_processor_info` and `thread_info` calls and returns the
  same aggregate.
- **Where rows are written.** `fcp_aa` writes each ledger row from `run_length`'s callback
  through stdio, so a buffered write of about 4 KB falls between batches, inside rounds, about
  every 17 rows. `fcp_clockdiag2`'s callback keeps the row in memory and reads the clock once for
  its time. It writes and flushes its files after the preflight and after each length, outside
  `run_length`, so no file write falls inside a round.
- **No statistic.** It computes no T, no a and no A/A statistic.

A full pass refuses to start unless the build is Release with `FCP_NATIVE` on, the configuration
of the pinned `fcp_aa`. Each pass also checks that every top-band length's median instructions per
call is within 1% of m1-aa-6's.

## The passes
All passes run on one night, on the 35 W adapter (the launcher refuses to start on another),
with the lid open. Optimized Battery Charging
is off and any charge limit is at 100%, so that the battery charges to full and then holds.
1. **charging**: InstantAmperage ≥ +2000 mA at the gate (m1-aa-6 had +2495 mA).
2. **idle-1**: 0 ≤ InstantAmperage ≤ +100 mA at the gate, with the battery full or holding
   (FullyCharged, or not IsCharging).
3. **idle-2**: the same gate, at least 60 minutes after idle-1 ended. It is the null control:
   it shows how much two passes under the same condition differ.

The launcher waits at least 45 minutes with no pass before each pass, and the preflight's
15-minute load must be below 1.5, as for the A/A runs. Outside the passes it logs the battery
state every 2 minutes; a pass reads its own before each length. No pass starts between 06:00 and
18:00 local time. A launch from 06:00 to 17:00 is refused, since from a low battery the charging
window would close before 18:00; from 17:00 to 18:00 the launcher waits for 18:00; after a night
it ends at 06:00.
If the battery reaches 80% or full before the charging pass's first attempt starts, the night has
no charging pass.

## What a pass records
- `config.tsv`: first `tool`, `diagnostic clock-diag-2`, `scored no` and `aa_attempt no`, then
  `fcp_aa`'s values in force, then the tool's keys.
- `ledger.tsv`: `fcp_aa`'s 18 columns, then `t_us`.
- `rounds.tsv`: per round try, the window and host load of flag 4 recomputed from the samples,
  and the load on the P and E clusters.
- `power.tsv`: every battery read.
- `lengths.tsv`: per length, which cells are missing and why, with first-try numbers pooled over
  the plan and the twin.
- `pass.tsv`: the pass's summary, written last. If a write fails after `config.tsv`'s `exit`
  line, `pass.tsv` and the process's exit are the record.

Nobody computes a, T or an A/A statistic from these ledgers. They are never pooled with, or
substituted for, the lengths of any A/A run.

## Validity
A pass is valid only if all of these hold:
- it exited 0 with all 69 lengths run;
- its reference passed deviation 4's guard;
- every top-band length's median first-try instructions per call is within 1% of m1-aa-6's;
- the battery held its condition in at least 90% of the distinct battery updates during its
  lengths (charging: ≥ +1500 mA; idle: −100 to +100 mA), on the same adapter watts as the other
  passes;
- at least 10 of the 11 high-power lengths kept at least 20 rounds.

## The measures
**The 11 high-power lengths** are those with IPC ≥ 3.8 and a call ≥ 0.8 ms in m1-aa-6: 420175,
518616, 393660, 714420, 204120, 317520, 235298, 663552, 500000, 214326 and 236196.
- **L2**: the top-band lengths lost with flag 2. A length counts if a plan or twin batch in a kept
  round stayed flagged after its re-runs with flag 2 on its last try. It also counts if the length
  was lost to rounds while a sentinel stayed flagged with flag 2 in a try of the round that was
  lost. On m1-aa-6's ledger this gives 10.
- **The idle margin** holds when each high-power length has a median first-try f/f_ref ≥ 0.99 and
  at most 5% of its first tries carry flag 2.
- **The coverage rule** is `aa_coverage`'s void rule (c) applied to the pass's present lengths.
- **The shift** between two passes is the count of high-power lengths whose medians differ by
  ≥ 0.005. Differences are taken in the 5 decimals that `pass.tsv` records.

## The reading
`fcp_clockdiag2 --read` applies this table. The launcher saves its output right after the last
pass; that saved output is the reading of record.

| Reading | When | m1-aa-7's change |
|---|---|---|
| **not_enough** | a valid idle pass fails the coverage rule or has L2 ≥ 2 | a battery rule alone is not enough; back to the author with the data |
| **marginal** | no valid idle pass fails, but one misses the idle margin | back to the author: a battery rule may pass, without margin |
| **noisy** | both idle passes hold with margin, but their shift is ≥ 5 of 11 | back to the author: passes under one condition differ as much as the effect |
| **battery_rule** | every valid idle pass holds with margin (at least one valid idle pass), and the charging pass reproduces the loss: it is valid with L2 ≥ 5, or lower than idle-1 (idle-2 if idle-1 is not valid) by ≥ 0.005 on ≥ 9 of the 11, or it exited 5 at the reference guard | the battery rule: the preflight gate of an idle pass, and fcp_aa logs the battery before each length |
| **battery_rule_unconfirmed** | as battery_rule, but the charging pass is missing, invalid or does not reproduce the loss | the battery rule, since it fixes the condition that held. The cause is reported as not shown |
| **invalid** | no valid idle pass, or the valid passes ran on different adapter watts | no decision |

If idle-2 is missing or not valid, the reading uses idle-1 alone and says that there is no null
control; if idle-1 is missing or not valid, it uses idle-2 alone in the same way. `--read`
refuses idle-1 and idle-2 that are the same directory.

How a battery that leaves the idle state during m1-aa-7 is handled is fixed in the deviation
entry for the change, before m1-aa-7 runs.

Any value chosen from this diagnostic's data, such as a spin length or a flag-2 value, is reported
in that entry as chosen after these passes had been seen.

## Exit codes of a pass
| Code | Meaning | Files | Launcher |
|---|---|---|---|
| 0 | every length run | written | done |
| 1 | a sentinel batch stayed flagged in the preflight | kept | one more attempt, into a fresh directory, 10 minutes later |
| 2 | a usage, length, build or `--out` refusal | none | stop |
| 3 | it ran, but an output write failed | partial | stop |
| 4 | the battery gate was not met | none | wait and retry |
| 5 | the reference guard failed (a smoke pass reports it and runs on) | kept | one more attempt, into a fresh directory, 10 minutes later |
| 6 | the preflight or QoS failed (an unreadable InstantAmperage fails the preflight) | none | wait and retry |
| 7 | the battery could not be read | none | stop |
| 8 | the output directory is missing, an output file already exists, or one could not be created | none | stop |

An attempt that stops with exit 1 or 5 has timed only the sentinel, for a few seconds, so the
second attempt does not wait another 45 minutes. The reading reads each pass's last attempt, from
its `pass.tsv`.

## What it cannot tell
- Die temperature is not readable without privileges, so heat is seen only through the battery's
  temperature.
- The passes run at different hours of one night, so time of night is not controlled. The two
  idle passes measure how much that matters under one condition.
- One night gives one charging pass. An effect smaller than the shift between the two idle passes
  cannot be told apart from noise.
