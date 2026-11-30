# Clock diagnostic 2: the night's steps

The pinned build is `clockdiag2-bin-bfc7689`: the Release build of main `bfc7689` (PR #17), with SHA256SUMS. The launcher checks it.

During the day:
1. **Battery settings (yours):** turn Optimized Battery Charging off. Set any charge limit to 100%.
2. **Drain the battery** to 10–20% by working unplugged.

At launch, from 17:00 or later in the evening:

3. Plug in the **35 W adapter**, not the 17 W one. The launcher refuses any other adapter. To check first, run this and look for `adapter_w 35`:
   ```bash
   ~/fft-decision-tree-review/clockdiag2-bin-bfc7689/fcp_clockdiag2 --state
   ```
4. **Plug in as you launch**, not earlier, so the battery is still low enough for the charging pass.
5. Keep the lid open. Quit the Claude app and Chrome.
6. From Terminal:
   ```bash
   D2_BIN=$HOME/fft-decision-tree-review/clockdiag2-bin-bfc7689 /usr/bin/caffeinate -i -s ~/fft-decision-tree-review/diag2.sh
   ```
   Never set `D2_TICK`, `D2_QUIET`, `D2_GAP` or `D2_RETRY`; they exist only for the launcher's own test.
7. Leave the Mac alone until morning.

What happens, with a 22:00 launch at 15%:
- **About 22:45:** charging pass, after 45 quiet minutes and once the 15-minute load is below 1.5.
- **About 01:00:** idle-1, once the battery is full or holding at 0 to +100 mA.
- **About 02:15 or later:** idle-2, at least 60 minutes after idle-1.
- **Then:** the reading is saved.

No pass starts from 06:00. A launch between 06:00 and 17:00 is refused.

In the morning everything is in `results/dev/clock-diag-2/`. `reading.txt` is the reading of record, and `launcher-log.txt` shows every wait and attempt.
