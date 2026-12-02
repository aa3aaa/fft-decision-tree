# m1-aa-7: the run steps

m1-aa-7 is the last A/A that deviation entry 4 allows. It runs under deviation entry 5. If it
fails, the M1 exit's A/A criterion is reported as not met.

The pinned build is `~/fft-decision-tree-review/aa-bin-9cdd9a1`. It is the Release build of
`9cdd9a1`, deviation 5's merge commit (PR #20), and its SHA256SUMS:
- fcp_aa `61d1973e4577187d6eb12fb58ec18f9347fdee47bfde405121dd450021595ad3`;
- fcp_preflight `b714795f4e1187685a16520b61b9b6df0db06b4037ac3adac96e078e5544b198`.

The launcher refuses any build whose commit is not on main or does not hold entry 5.

**What the preflight now needs (entry 5; checked):** AC power and an idle battery:
- ExternalConnected 1;
- InstantAmperage from 0 to +100 mA;
- the battery full or holding.

A charging battery fails the preflight, and the launcher waits for up to 8 hours.

**Run steps (not checked):**
1. Optimized Battery Charging off, and any charge limit at 100% (System Settings, Battery).
2. The **35 W adapter**, with nothing plugged into its other port.
3. Plug in and let the battery reach full first. From a low battery that took about 2.5 hours on
   the diagnostic night; the launcher waits either way.
4. Keep the lid open. Quit the Claude app and Chrome.
5. From Terminal:
   ```bash
   AA_BIN=$HOME/fft-decision-tree-review/aa-bin-9cdd9a1 /usr/bin/caffeinate -i -s ~/fft-decision-tree-review/aa7.sh; echo "aa7.sh exit $?"
   ```
   Never set `AA_TICK`; it exists only for the launcher's own test.
6. Leave the Mac alone until it ends. Don't press Ctrl-C or close the Terminal window. The run
   itself takes about 15 to 20 minutes after the preflight passes (m1-aa-6 took 16).

The time of day is your choice and is recorded. Every session in which the top band held ran
between 02:58 and 04:41, and m1-aa-6 failed at 19:16 while charging, but entry 5 sets no time
rule.

Everything goes into `results/dev/m1-aa-7/` (fixed; the launcher takes no other folder):
- `stdout.txt`: the values in force, every length, the battery report and the A/A result;
- `ledger.tsv`, `summary.tsv`, `config.tsv`, and `power.tsv` with the battery reads;
- `preflight-wait-log.txt`: every wait, every launch, and how the launcher ended;
- `stopped-N/`, if any: launches that stopped before their first length. They stopped at the
  system checks, QoS, creating their files, writing `config.tsv`, the sentinel batches or
  deviation 4's reference guard. They are not the A/A; the launcher launches again. The first
  launch that reaches its first length is m1-aa-7, whatever happens after that.

**How the launcher ends.** Its last line, also in the log, says what happened and the exit code:
- **fcp_aa's own code** (0 pass, 1 fail, or a crash code such as 134): that launch reached its
  first length, so it is m1-aa-7, passed or failed.
- **3:** the 8 hours ran out and no launch reached its first length, so no A/A ran. No launch
  starts after the 8 hours, even if the Mac slept.
- **4:** the launcher cannot tell whether the last launch reached its first length. Its output
  shows a failed `power.tsv` write, or none of fcp_aa's stops from before the first length.
  The launcher launches no more. Don't run it again: tell me, and we decide from `stdout.txt`
  whether that launch was m1-aa-7 (entry 5).
- **5:** the folder changed under the launcher, or it could not keep or name what a launch left
  (for example a full disk). This can happen before or after a launch, and the log says which.
  Tell me before anything else runs.
- **6:** a signal stopped it: Ctrl-C, the Terminal closed, or a logout. If a launch was running,
  the launcher first sorts that launch as above, and the log names the signal. It then launches
  nothing more. If the launch had reached its first length, it is still m1-aa-7, and the code
  is fcp_aa's (130 after Ctrl-C). Tell me.
- **2:** it refused, and this start launched nothing. The cause is one of:
  - wrong binaries, or `AA_BIN` unset;
  - a commit not on main;
  - a folder that already holds a run;
  - `.aa7.lock`, which means another launcher is running, or one ended without removing it (the
    Mac stopped mid-run). Don't delete the lock yourself: tell me, and we look at the folder
    first.

Only one launcher runs at a time.
