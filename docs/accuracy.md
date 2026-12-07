# The accuracy check

Status: **a piece of PR F of M4**, built early because it needs only the planner, the loader and the
reference. It is the check of `docs/prereg.md` §4 for one plan, and the tool that runs it over a list
of plans. Step 2 of the model freeze (§2) runs it to write `results/prereg/accuracy-model-v1.tsv`:
every model-v1 planner's plan and every audit plan, on every test length. That file is not written
here.

- Code: `tests/plan_accuracy.hpp`, and the tool `fcp_accuracy` (`tests/plan_accuracy_main.cpp`).
- Tests: `tests/plan_accuracy_test.cpp` (`fcp_plan_accuracy_tests`).

Nothing here times anything. Before step 2 it runs only on train and unlisted lengths: a fitted
planner never plans a test length before then (§2), and the tests call `require_non_test` on every
length they use.

## 1. The check

For a tree t of length N, in one direction and placement:
1. **Lower** t (`planner::lower`). A tree with no plan in format v1 stops here with the verdict
   `no plan: <limit>`, as deviation 6 says for the audit sample.
2. **Hash** the blob: its SHA-256, which names the plan in the output.
3. **The bound** is 8·u·L, with u = 2^−53 and L = `accuracy_depth(with_kernel_depths(t))`, the L of
   `docs/plan.md` §3.
4. **Load** the blob with `fcp_load`. A blob the loader rejects, or loads with another N or other
   flags, gets `rejected: <status>`. This should never happen: the lowering and the loader are
   tested to agree, so a rejection is a bug in one of them.
5. **Run** the plan on the four inputs of §4 (`ref::accuracy_inputs`: SplitMix64 from 'FCPACCU1',
   three random vectors, then the impulse). The memory the plan should not read starts as NaN, so a
   read of it shows up as a NaN error.
6. **Compare** each output with the double-double reference: the naive O(N²) sum for N ≤ 16384, the
   double-double FFT above (its agreement with the naive sum is checked by
   `tests/exit_reference_test.cpp`). The error is ‖ŷ − y‖₂ / ‖y‖₂ over the real and imaginary parts
   together, and the plan's error is the largest of the four.
7. **The verdict** is `pass` when that error is at most the bound, and `fail` otherwise, a NaN
   included.

The inputs depend only on N, so restarting the generator for each (plan, N), as §4 says, gives the
same inputs as computing them once per N. `fcp_accuracy` computes them and their reference once per
N.

The inverse runs on conj(x), whose unscaled inverse DFT is conj(DFT(x)), so one reference serves
both directions. §4 checks the forward direction only.

## 2. `fcp_accuracy`

```
fcp_accuracy --plans FILE --out FILE [--inverse] [--in-place]
```

**Input.** A tab-separated list, `#` comment lines allowed, in one of two forms:
- `n role tree`, the tree in its canonical text (`planner::to_text`);
- the table `fcp_audit` writes ([planners/audit.md](planners/audit.md)), whose plans take the role
  `audit_00` to `audit_63` by their place.

Rows come in ascending N, so each N's reference is computed once.

**Output.** A comment line naming the direction and placement, then one row per plan:

| Column | |
|---|---|
| n | the length |
| role | from the input |
| sha256 | of the blob; `-` with no plan |
| L | the accuracy depth; `-` with no plan |
| bound | 8·u·L |
| error | the largest of the four; `NA` when the plan did not run |
| verdict | `pass`, `fail`, `no plan: ...` or `rejected: ...` |

It never overwrites `--out`. It exits 0 when every plan was checked, whatever the verdicts, and 2 for
a usage error, a malformed list or tree, a tree of another length, or an output it cannot write.

## 3. On the train lengths

The audit sample of the train lengths, forward and out of place, as `fcp_audit --set train` draws
it:

| N | Plans | pass | no plan | fail | rejected |
|---|---|---|---|---|---|
| ≤ 4096 | 5 184 | 5 077 | 107 | 0 | 0 |
| 4097 to 65536 | 2 624 | 2 265 | 359 | 0 | 0 |
| 65537 to 1 048 576 | 2 432 | 1 912 | 520 | 0 | 0 |
| all 160 | 10 240 | 9 254 | 986 | 0 | 0 |

Every plan that lowers passes, with its error at most 0.061 of its bound (at N = 12); above 65536
it is at most 0.026. The 41 lengths from 4097 to 65536 took 140 s and 0.5 GB at most. The 38 above
65536 took 27 minutes, run one length at a time, and 3.0 GB at most (at N = 785033). The largest N
take the most memory: the reference of N above 16384 holds four double-double vectors, and the
plan's work area can be many times N.

986 of the 10 240 plans (9.6%) have no plan in format v1, 879 of them above N = 4096. Each one's tree
would need more than the 64 tables the format takes. §4 below keeps them as "no plan".

## 4. For the author

- **Placement.** §4 names the direction (forward) but not the placement. The freeze should check
  each plan in the placement its sessions time it in. The audit sample is drawn out of place here,
  which is what `fcp_audit` assumes unless given `--in-place`.
- **Unlowerable audit trees** leave the sample before this check, as deviation 6 says; this check
  reports them as `no plan` rather than dropping them silently, so the count is in the file.
