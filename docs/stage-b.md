# Stage B: whole plans timed on train lengths

Status: **PR C of M4, third part.** This is the tool that times Stage B's training plans
(`docs/plan.md` §3, Calibration), and `fcp_fit` (§5), which turns its timings into the six fits.
It times a list of plans it is given. Which plans go on that list (the top 16, the neighbours and
the random plans of [fit.md](fit.md) §4) is decided separately.

- Code: `bench/stageb.*` (the list, the rows and the driver) and `bench/stageb_main.cpp`; the fits
  in `bench/fits.*` and `fcp_fit` (`bench/fits_main.cpp`, §5).
- Tests: `tests/stageb_test.cpp` (`fcp_stageb_tests`) drives the session on a fake clock and times
  nothing; no test runs `fcp_stageb`. `tests/fits_test.cpp` (`fcp_fits_tests`) fits made-up times.

## 1. The rules it keeps

- **Train lengths only.** Every plan's length must be a train length of
  `results/prereg/lengths.tsv`. The tool refuses the whole list otherwise, before anything runs.
- **Plans are timed whole.** Each plan is lowered forward and out of place, as in Stage A and
  `fcp_aa`. No node of a plan is timed on its own (`docs/prereg.md` §2, the node rule).
- **The harness of `docs/prereg.md` §3**, as `fcp_aa` and `fcp_micro` use it:
  - the preflight and the bench lock, run with `--max-load15 1.5` as Stage A is
    ([stage-a.md](stage-a.md), Running it);
  - the sentinel's preflight and deviation 4's guard on the reference frequency;
  - batches, their flags and re-runs;
  - every blob written to a file and read back before each batch.
- **11 rounds**, as agreed for Stage B on 7 Dec, not §3's 31.

## 2. The plan list

```
fcp_stageb --plans FILE --out DIR [--run K] [--max-load15 X]
fcp_stageb --smoke --plans FILE --out DIR
```

The list is tab-separated with the header `n id tree`. Lines starting with `#` are skipped.
- **tree:** the plan's tree in its canonical text (`planner::to_text`), as `fcp_audit` and
  `fcp_accuracy` write it.
- **id:** 1 to 40 of `[A-Za-z0-9_.-]`. It is unique within its length. `sentinel` and `round` are
  reserved.
- **vDSP's entry points:** a tree of `vdsp:dft` or `vdsp:fft` times that entry point of the vDSP
  wrapper, forward and out of place, in place of a plan ([vdsp.md](vdsp.md)). This is for the
  train timing that fixes the wrapper's entry-point rule, whose list is
  `bench/vdsp_rule_plans.tsv`. Such a line has no plan bytes, and `fcp_fit` refuses a list that
  holds one.

Before the preflight, the tool refuses the list (exit 2) if any of these holds:
- a length is not a train length;
- an id appears twice at one length;
- a tree is not one of its length, or has no plan in format v1;
- a `vdsp:` tree names neither entry point, or one that vDSP does not take at its length;
- two plans of one length have the same bytes, or one entry point appears twice at a length.
  Plans are compared by a 64-bit FNV-1a hash of their bytes, and in full when two hashes match,
  so the check holds at most two plans' bytes at once (random plans reach 450 MB);
- a length has more than 64 plans. 64 is the most the sample can hold: 16 top plans shared by
  the three seeds, plus 10 neighbours and 6 random plans for each seed.

## 3. The session

The steps are `fcp_micro`'s, with lengths in place of its groups:
1. the refusals above, `--out` (an existing directory, never under `results/raw` or
   `results/prereg`), and no output file there already;
2. the preflight and QoS;
3. the output files and `config.tsv`'s values in force;
4. the seed `'FCPSTGB1'` + K − 1 for `--run K`;
5. the sentinel's preflight and the reference guard;
6. the lengths in a shuffled order. For each length:
   - a battery read;
   - each plan's probe;
   - 11 shuffled rounds over its plans, with the sentinel opening each round.

**Smoke** (`--smoke`) times the first plan of each length for three rounds. It needs only the bench
lock and no fuzz processes, and it reports a failed reference guard instead of stopping. Its
`--out` may not be under `results/`.

**Duration.** A batch costs about 0.11 s: its 0.1 s spin, its untimed call and at least 100 µs of
timed calls. A length with P plans takes about 11 · (P + 1) · 0.11 s, plus its probes. For 160
lengths of 64 plans that is about 4 hours. The smoke run takes a few minutes.

## 4. Output

All files are opened "wx" in `--out`; none is ever overwritten.

| File | What it holds |
|---|---|
| `config.tsv` | every value in force, the preflight, the host, the plan list's path; at the end the order of the lengths, the sentinel, the wall time and the exit |
| `ledger.tsv` | one row per batch, as `fcp_micro` writes it; group is the length's place among the list's lengths, ascending |
| `cells.tsv` | one row per plan: n, id, group, m, T in ns (the median over the rounds), cycles and instructions per call, status (`timed`, `missing` or `not_run`), and the tree |
| `power.tsv` | the battery reads: the preflight's, one before each length, and one at the end |
| `summary.tsv` | per size band the lengths, plans and missing plans; the logical batches still flagged after their re-runs; whether more than 25% of the plans are missing; and that Stage B has no pass or fail |

`cells.tsv` holds each plan's tree, so it is the fits' input on its own: the features of a plan
come from lowering its tree, as `fcp_prior` does for Stage A's plan cases.

**Exit codes** are `fcp_micro`'s:

| Exit | Meaning |
|---|---|
| 0 | every length ran |
| 1 | a sentinel batch stayed flagged in the preflight |
| 2 | a refusal before anything ran: the list, the run number, the build (a full run needs Release with `FCP_NATIVE`) or `--out` |
| 3 | `config.tsv` could not be written (nothing timed), or a length's blob could not be written (the run stopped there) |
| 5 | the reference guard failed in a full run |
| 6 | the preflight or QoS failed |
| 8 | `--out` missing, an output file already there, or one that cannot be created |

Exits 2, 6 and 8 time nothing and leave nothing behind.

## 5. The fits: `fcp_fit`

```
fcp_fit --cells CELLS_TSV --plans LIST --prior THETA --seed F --out-b2 FILE --out-b1fit FILE
```

`fcp_fit` turns a Stage B run into B2_f and B1′-fit_f, as `docs/prereg.md` §5 defines them, by the
procedure of [fit.md](fit.md) §3. It times nothing.
- **The rows** are seed f's training plans, given as a plan list in the format above. Each must be
  in `cells.tsv` with the same tree. A plan that is missing or was not run is left out and listed.
- **Each row's features** come from lowering its tree, forward and out of place, with the feature
  constants in force. Its time is its T.
- **B2_f** is the fit with the Stage A prior θ0 (`fcp_prior`'s θ file), every coefficient free,
  the folds of 'FCPFIT0f' and the λ grid.
- **B1′-fit_f** is the same fit on the same rows, weights, folds and grid. Only the coefficients
  B1′-fit keeps are free, with their Stage A values as the prior; every other is 0.
- **Output.** Both θ files, which `fcp_explain` and the planners read, and a report: the plans
  used and left out, and for each fit λ, the cross-validation errors, the merges, the condition
  numbers, the error, and each coefficient with its prior, value and VIF.

It writes nothing if more than 25% of the seed's plans are left out. Exit codes: 0 written; 2 a
usage error, an input it cannot read or refuses, or an incomplete sample; 8 an output that exists
or cannot be written.

The tests plant times that are exactly θ0's prediction. Then θ0 has no error and no ridge cost, and
both fits must return it.

## 6. Not here

- **The sample.** `fcp_top16` writes the top 16 of fit.md §4 as a plan list in the format above
  ([planners/top-plans.md](planners/top-plans.md)), and `planner/random_plans.hpp` draws the
  random plans ([planners/random-plans.md](planners/random-plans.md)) and
  `planner/neighbours.hpp` the neighbours ([planners/neighbours.md](planners/neighbours.md)).
  `fcp_sample` writes each seed's list and their union ([planners/sample.md](planners/sample.md)).
  A seed's plan list and the union that
  `fcp_stageb` times are both plan lists in the format above.
- **Large plans.** Random plans can be large (up to 450 MB near 2^20, mostly tables). The
  duplicate check of §2 compares them by hash. While a length runs, each of its plans is a blob
  file that the batches read back, so a length with many such plans writes several GB (at 966056,
  18 random plans of about 400 MB each would be about 7 GB) and reads each back before every
  batch. The files go when the length ends.
- **The feature constants.** Stage A's bend points set T₁ and T₂ (`docs/fit.md` §2). These tools
  use `feature_params`' defaults, and `fcp_prior` writes θ0 only once a commit has made them the
  rule's values.
