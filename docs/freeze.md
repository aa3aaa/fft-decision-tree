# The model freeze

Status: **done, and frozen.** Steps 1 to 3 were made on 26 and 27 Dec 2026, after two dry runs of
all three ([eval.md](eval.md) §11). `fcp_freeze check` found nothing left on `a1ee076`, and the tag
`model-v1` was pushed on it at 2026-12-26T22:06:41Z. The frozen paths stay as they are until the
tag `freeze-end`, and `tools/check_frozen.sh` holds them to it in CI.

The tools that make the files of `docs/prereg.md` §2's three steps, and the check of a commit before
the tag `model-v1` goes on it. Nothing here times anything.

**From step 1 until the tag**, code changes only to fix a failure that step 2 or step 3 finds. Each
change is listed in the commit that adds `accuracy-model-v1.tsv`, and nothing is refitted
(`docs/prereg.md` §2). There was none: step 2 found no failure ([accuracy.md](accuracy.md) §5).

- Code: `bench/freeze.*`, `fcp_freeze`, `fcp_slotlist --eval` and `fcp_vdsp_accuracy --eval`.
- Tests: `tests/freeze_test.cpp`, on a bare repository in a temporary directory and a made-up length
  table.

## 1. The lock on the test lengths

§2 keeps the fitted planners off every test length until step 1 is done. Step 1 is done when a
commit on GitHub's `main` has `results/prereg/eval-args.tsv` and the six fits that it names. So
`--eval` reads both from the commit that the checkout is at, and refuses unless:
- the checkout has no changed file, and its commit is on the remote's `main`;
- the commit has `eval-args.tsv`, whole and well formed ([eval.md](eval.md) §5);
- every slot names the same six fits and the same accuracy file, and E0 and T0 the same vDSP rule;
- the E and T slots' lists are under `results/eval/`, and every other file is under
  `results/prereg/`, which CI compares with the tag;
- the six fits are there, and parse.

No θ, length, rule or accuracy file is an option of `--eval`. Without it, the tools take train
lengths only, as before.

## 2. The steps, as commands

**Step 1**, one pull request. The fits go to `results/prereg/fits/` unchanged, and the options of
every slot to `eval-args.tsv`:
```
fcp_freeze args --vdsp RULE --time-limit-s S --watchdog-s S --max-load15 1.5 \
    --out results/prereg/eval-args.tsv
fcp_audit --set testA > results/prereg/audit-testA.tsv
fcp_audit --set testB > results/prereg/audit-testB.tsv
```
- RULE comes from the vDSP session ([vdsp.md](vdsp.md) §4). The two times come from the rehearsals:
  172800 and 3600 ([rehearsals.md](rehearsals.md) §7).
- The null control's tables go to `results/prereg/null-control/` ([gate.md](gate.md) §6), and the
  rehearsals' branches are merged.

**Step 2**, from step 1's commit on `main`:
```
fcp_slotlist --eval --for-accuracy --out PLANS
fcp_accuracy --plans PLANS --out results/prereg/accuracy-model-v1.tsv
fcp_vdsp_accuracy --eval --out results/prereg/vdsp-accuracy.tsv
```
and from the commit that adds the accuracy file:
```
fcp_slotlist --eval --slot S1 --out results/prereg/s-slots.tsv
```
One list serves S1 to S3. A planner's plan that failed the check is left out, and the list says so.

**Step 3**, for both presets:
```
PRESET=release tools/check_builds.sh COMMIT OUT fcp_slot > RELEASE.tsv
PRESET=release-b2 tools/check_builds.sh COMMIT OUT-B2 fcp_slot > B2.tsv
fcp_freeze builds --release RELEASE.tsv --release-b2 B2.tsv --out results/prereg/builds.tsv
fcp_freeze check
```
`builds` refuses two copies that differ, two builds that do not, and two compilers or SDKs. The four
trees need about 5 GB, since each holds the rehearsals' records. Keep `OUT-B2`: S2, E2 and T2 run
its `1/build/release-b2/bench/fcp_slot`. Each step's files must be on
`main` before the next step's commands run, since the tools read them from the commit.

**After E0 and after T0**, the same tool makes the list of E1 to E3 and of T1 to T3, with the plans
that B3m and B4 chose:
```
fcp_read --eval E0 --out OUT
fcp_slotlist --eval --slot E1 --choices OUT/choices.tsv --out results/eval/e-slots.tsv
```
If E0 ended early, `fcp_read` writes no `choices.tsv` ([reader.md](reader.md) §5), and the list is
made without `--choices`. The launcher compares the list with what E0 chose before it starts E1
([eval.md](eval.md) §5).

## 3. `fcp_freeze check`

It reads the commit that the checkout is at, and prints one line for each thing that the tag needs,
`ok` or `left`. It exits 0 only when nothing is left. After the tag, a fault in a frozen file can
only be reported, not mended, so the check is what the launcher and `fcp_slot` will ask later:

| Line | What must hold |
| --- | --- |
| step 1 | §1 |
| plan lists | S1's, S2's and S3's pass `fcp_slot`'s own check, with the accuracy file's plans |
| the audit sample | the two files are what the sampler draws |
| `builds.tsv` | two builds, one compiler and one SDK |
| the null control | a gate set that is not empty, and none of the nine conditions passes |
| the rehearsals | a valid S slot and E1, and E0 at the three largest train lengths of `prime_smooth`, `prime_rough` and `large_pf`, in the commit |
| the tag | not there yet |
| the accuracy file | every test length has its 74 lines, and each of the ten planners, run again, gives the plan listed |

The last one plans every test length with every planner again. It takes most of an hour.

It does not judge the time limit of a part or the watchdog's time against the rehearsals. A person
does ([rehearsals.md](rehearsals.md) §7).

## 4. Builds

Step 3 made them on 26 Dec 2026 from step 1's commit, `ee420ba`; no code has changed since. For each
preset, two clean builds in directories of different names gave the same `fcp_slot`, and neither
holds its path or the commit. `results/prereg/builds.tsv` has the whole hashes:

| Build | Preset | SHA-256 |
| --- | --- | --- |
| 1 | `release` | `8a8c2d63…e881c5` |
| 2 | `release-b2` | `1c0087d4…ac11b58` |

`tools/compare_builds.py` finds that the two differ as §3 says and in nothing else. The compiler was
Apple clang 21.0.0 (2100.5.3.3) with SDK 27.3. An Xcode update changes the hashes, so a copy of each
binary is kept: a slot may run any copy whose SHA-256 is listed.
