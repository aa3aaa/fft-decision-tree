# The figures and tables

Status: **the figure and table code of M5**, built before any eval slot has run. `docs/prereg.md`
§2 has it frozen at `analysis-frozen`, before T0. It has run on made-up tables, and on
22 Dec 2026 on the null control's ([gate.md](gate.md) §6).

- Code: `tools/plot.py` (Python's standard library alone; SVG and Markdown).
- Test: `tests/plot_test.py`, run by CTest as `plot_draws_the_reports`.

It works out no outcome. Every outcome is read from a report of `fcp_gate` ([gate.md](gate.md)) or
`fcp_outcomes` ([outcomes.md](outcomes.md)). The two figures that need a value per length, which no
report has, take it from the times table, under the checks of §4.

## 1. The command

```
python3 -I tools/plot.py --out OUT DIR...
```

Each `DIR` holds one set: S, E or T. `OUT` must not exist. Exit status: 0 done, 1 the inputs do
not agree or do not parse, 2 a usage error. Nothing is written unless every input is accepted.

`fcp_read --eval` ([reader.md](reader.md) §5) writes a set's tables to its directory. The reports go
beside them, under these names:

| File | Made by | Sets |
|---|---|---|
| `gate.txt` | `fcp_gate --times gate-times.tsv --excluded excluded.tsv` | S, T |
| `gate-above-64.txt` | the same with `--above-64` | S, T |
| `gate-n8.txt`, `gate-root18.txt` | the same with `--without n8`, `--without root18` | T |
| `outcomes.txt` | `fcp_outcomes --plans plans.tsv --times times.tsv --planning FILE` | E, T |
| `outcomes-n8.txt`, `outcomes-root18.txt` | the same with `--without n8`, `--without root18` | T |

- `FILE` is the `planning.tsv` of E0 for E, and of T0 for T.
- A report made with `--above-64` or `--without` says so in its first line, whether or not a length
  went for it. `plot.py` refuses one whose name says otherwise.
- T's `fcp_outcomes` also takes `--test-a-plans` and `--test-a-times`, with E's two tables.
- **As written.** A report made from `gate-times-written.tsv` or `times-written.tsv` has `-written`
  after its first word: `gate-written.txt`, `gate-written-above-64.txt`, `outcomes-written-n8.txt`.
- `sessions.tsv` and `attempts.tsv`, both `fcp_read`'s, are read when they are there.
- **An attempt with tables of its own** ([reader.md](reader.md) §6) has its reports beside them:
  `S2-4.gate.txt`, `E1-7.outcomes.txt`, and both for a T slot.

**`eval/reports.py` makes them all**, and leaves none unless every one is made and `plot.py` takes
them:

```
python3 -I eval/reports.py --bin BIN [--planning FILE] [--test-a DIR] SET
```

`BIN` has `model-v1`'s `fcp_gate` and `fcp_outcomes`. `DIR` is E's directory, for T. It works out
nothing and prints no outcome. It says what it left out: planning times when E0 or T0 ended early,
the reports as written when `fcp_read` wrote no tables for them, and the confirmation of test-A's G
when E has no tables. Its test (`tests/eval_reports_test.py`) spells out the command behind each
report, and on 27 Dec 2026 it made the null control's committed report again, byte for byte.

**Then the figures and the README.** With every set opened so far, in place of the last figures
(`eval/open_set.py` does this and all of the above, [eval.md](eval.md) §10):

```
rm -r results/eval/figures
python3 -I tools/plot.py --out results/eval/figures results/eval/S results/eval/E results/eval/T
python3 -I eval/readme.py --write
```

`eval/readme.py` writes the README's results between two markers: the headline table, and one
sentence for each verdict, as registered first and then with the deviations.
- **The sentences are fixed.** The file has one for each verdict that the gate, G and test-B can
  have, a failed gate and an empty gap included. They were pushed before the first slot started, so
  they cannot lean on the numbers. The reports alone decide which is used.
- **It refuses** figures that were not made from these reports, sets opened out of order, a verdict
  that it does not know, and a report as registered that is missing without a reason.
- **`--check`** fails when the README is not what `results/eval/` gives. CTest runs it as
  `eval_readme_is_current`, so a set's reports, its figures and the README go into one commit.
- Its test, `tests/eval_readme_test.py`, meets every sentence. Thirty faults planted in the code,
  one at a time, each fail it.

## 2. What it draws

Each figure is made twice, for light pages and for dark ones (`-dark`), as `NAME-SET.svg` or
`NAME-SET-written.svg`.

| Name | Sets | What it shows |
|---|---|---|
| `gate` | S, T | Δ for each session and fit, its two-sided 95% interval, and the one-sided lower bound that decides |
| `gap` | E, T | G: the headline, the other fits, each session alone, and each group of `docs/prereg.md` §6 |
| `regret` | E, T | each planner's regret: geometric mean, p95 and largest |
| `planning` | E, T | each planner's median planning time against its geometric mean regret |
| `prediction` | E, T | B2_1's predicted time over the measured time, per length: its own plan, and the audit plans' median and middle half |
| `ratio-b1fit_1`, `ratio-b2minus`, `ratio-b3m`, `ratio-vdsp` | E, T | that planner's time over B2_1's at each length, by class, with the lengths where a claim is made filled in |

`tables.md` has every outcome as a table, the headline first. `claims-SET.md` has the complete
per-length claims, one table per pair.

- **Both versions.** §6 of the prereg has every outcome reported first as `prereg-v1` words it,
  with the deviated version beside it. So the `-written` version comes first. When the two reports
  are the same text, one version is drawn and the tables say so. When the outcomes as written cannot
  be computed, the tables give `sessions.tsv`'s reason.
- **Per-length claims** appear only as complete tables, as §6 asks. A `ratio` figure shows every
  length of its pair, whether or not a claim is made there.
- **What was not computed** has the report's own reason in its place, and no figure.
- **A slot that ended without a session.** Its set has no reports. The tables say that the gate does
  not pass, or that G is not computed, and list every attempt.

## 3. The names in them

| Name | Role in the tables | What it is |
|---|---|---|
| B0 | `b0` | the report's decision tree ([planners/b0.md](planners/b0.md)) |
| B1 | `b1` | a DP on the report's cost formulas ([planners/b1.md](planners/b1.md)) |
| B1′ | `b1prime` | a DP on the operations that the core executes ([planners/b1prime.md](planners/b1prime.md)) |
| B1′-fit (1) to (3) | `b1fit_1..3` | the comparator: B2's DP with fitted operation counts alone, one fit per seed |
| B2 (1) to (3) | `b2_1..3` | the cost model, one fit per seed ([planners/b2.md](planners/b2.md)) |
| B2⁻ | `b2minus` | B2 (1)'s coefficients in a DP whose state is the length alone ([planners/b2.md](planners/b2.md)) |
| B3m | `b3m` | B2's DP on measured times ([planners/b3m.md](planners/b3m.md)) |
| B4 | `b4` | every plan timed whole, or every top-level choice ([planners/b4.md](planners/b4.md)) |
| B4 less B3m | `b4_own` | B4's planning time without the B3m run before it |
| vDSP | `vdsp` | Accelerate's transform, at the lengths it takes ([vdsp.md](vdsp.md)) |

"The best plan found" is §6's best_N: the best of every planner's plans and the audit sample's,
chosen on the other two sessions.

## 4. What it checks

A report and a times table that do not belong together would draw a wrong figure without a sign of
it. So, for `outcomes.txt` and `outcomes-written.txt`, these come out again from the tables and must
equal the report's, to the digits it prints:
- the sum over 𝒩_G in G's numerator, and how many lengths it has;
- each pair's family size;
- the prediction error's count, median and p95.

It also refuses:
- a report whose lines or columns are not the ones it knows, or that stops early;
- a gate verdict that is not what the nine lower bounds give;
- a pair with fewer claim lines than the claims it counts;
- a report whose name says another choice of lengths than its text does;
- reports of two sets in one directory, or two directories of one set;
- a `sessions.tsv` that says the outcomes as written can be computed when their reports are missing,
  or the reverse;
- an attempt listed with statistics of its own whose reports are missing.

## 5. The test

`tests/plot_test.py` makes an S, an E and a T set, an E set whose E0 ended early, and an S set with
no session. The planners' times are made up, on lengths that `lengths.tsv` does not list, and the
reports come from the real `fcp_gate` and `fcp_outcomes`. Then:
- the files are the ones expected, each SVG parses, and every mark and label is inside its picture;
- in `gate`, `gap`, `regret` and `ratio-b1fit_1`, each mark is within 0.2 px of where its value
  belongs;
- the filled dots are as many as the claims, and the claims file has every one;
- the tables have both versions, the reasons, and a void attempt's own statistics;
- thirteen changed copies are refused, each with its own reason.

Eight faults planted in the code, one at a time, each fail it: among them, dots filled where no
claim is made, G drawn at the wrong end of its interval, a bent scale, a claim left out, and the
checks of §4 removed.
