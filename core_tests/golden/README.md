# Golden blobs of plan format v1

These files pin what a v1 blob means: fixed bytes with fixed expectations, so that a change of
meaning made in the core, the model and the planner together is still seen. `docs/format.md` is the
contract. This directory is a check on it, not a second definition.

## Files

- `<stem>-<combo>.blob`: a positive blob, which `fcp_load` accepts. The combo is the header's flags:
  `fwd` (0), `inv` (1), `fwd-ip` (2), `inv-ip` (3). Most come from the C++ planner: every family and
  variant it has, and then what adds another radix, slot or loop shape. The stems `hand-*` and
  `limit-*` are built by hand: legal v1 plans that the planner does not write (SUM, ADDB with r > 1,
  twiddle factors and roots that do not start at the first table entry, SCRATCH buffers out of order,
  plans at the format's caps).
- `h1-*.blob` to `f1-*.blob`: a negative blob, named after the rule that rejects it. It is a positive
  blob with one field changed. Every rule has at least one. The others change what a later version
  would extend (the version, sizes, flags, kinds, opcodes, radices, reserved and unused fields), go
  one past a cap (n, work_elems, the numbers of buffers, tables and ops, ndims, a loop count, a
  stride, an inner, the radix of GENERIC, SUM and ADDB, W) or below a minimum, or break a rule in
  another way that it names. The change may break a later rule too. The status is that of the first
  broken rule, in the order of `docs/format.md` section 6.
- `n<n>-fwd.io`, `n<n>-inv.io`: an input and its DFT, shared by all blobs of that n and direction.
  Each line is `x_re x_im y_re y_im` in C hex floats. x is the first accuracy input of
  `docs/prereg.md` section 4, and y is the double-double reference (`ref/`), rounded to double.
- `MANIFEST.tsv`: one row per file above, sorted by name.

No n here, and no length inside a tree, is a pre-registered test or stress length.

| Column | Content |
|---|---|
| file, bytes, sha256 | the file |
| status, name | what `fcp_load` returns, as a number and as a name; `-` for a vector file |
| n, flags, work_elems, work | what `fcp_plan_n`, `fcp_plan_flags`, `fcp_plan_work_elems` and `fcp_plan_work` return; `-` unless the status is 0 |
| L | the L of the accuracy bound 8uL (`docs/plan.md` section 3); `-` if the plan is not run |
| io | the vector file; `-` exactly when the plan is not run, because `work` is above 2^20 |
| source | the plan tree, or `hand:` and what it is; for a negative blob, its base and `<offset>/<width> <old> -> <new>` in bytes, little-endian |

## Checks

- `core_tests/test_golden.c`, in the C driver, which the MSan and `-fbounds-safety` builds run too:
  each file's size and SHA-256, each blob's status by number and by name, and for a plan that loads
  its header values, its W and its output, within 8uL of the reference.
- `check_golden` in `tools/load_corpus.py`, a ctest fixture that runs before the C driver: the same for
  `tools/fmt_model.py` (the rule, not the number), with Python's SHA-256, and that this directory holds
  no other file, names that start with a dot apart.
- `fcp_golden_gen --check`, the ctest `golden_matches_planner`: the same files against today's
  planner, hand-built plans, reference and L. Everything is compared exactly but the values of COMPLEX
  tables, which may differ by 1e-13 in relative 2-norm per table.

The bits of an output are not compared, because v1 does not fix rounding.

## Rules

Until the freeze, the format is a draft and a golden file may be regenerated, but only together with
the format change that makes it necessary: in the same commit as `docs/format.md`, the core and the
model, with the reason in the commit message. A golden file is never regenerated to make a red test
green.

From the freeze on, a blob, a vector file and its manifest row are never changed or deleted; files are
only added. A change of meaning then needs a new `version`. If the planner stops writing a form, its
golden blob stays as it is, and `tests/golden_gen.cpp` must go on building the old plan, under the
same name and source. It has no code for that yet: the first such change adds it.
`tools/check_golden.sh` checks the rule about the files and the rows in CI's lint job.

The freeze is declared in `docs/format.md`, not here.

## How the files were made

`tests/golden_gen.cpp` writes all of them but this one:

```
cmake --preset dev && cmake --build --preset dev --target fcp_golden_gen
build/dev/tests/fcp_golden_gen --write /tmp/golden     # any new directory
diff -r -x README.md /tmp/golden core_tests/golden
```

The committed files came from preset `dev` on macOS 26.6.2 (arm64) with Apple clang 21.0.0
(clang-2100.4.1.1), and there the diff is empty. On another platform the last digits of COMPLEX table
values may differ, because the planner's twiddles come from the C library's `cos` and `sin`. Then
`golden_matches_planner` is the test that applies.
