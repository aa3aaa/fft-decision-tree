# Pre-registration provenance

`docs/prereg.md` §0: after each push of a tag, a start record, an attempt's ledger or a
deviation, its commit SHA and GitHub's push time are added here, within a day and never while an
attempt runs. Times are UTC.

The repository activity log (`GET /repos/{owner}/{repo}/activity`) records pushes to branches
only, not tags, so a tag's time comes from the repository events feed (`GET
/repos/{owner}/{repo}/events`, its `CreateEvent`), and the push of the tagged commit to `main`
is given from the activity log beside it.

| What | Object | Commit | GitHub's time | Source |
|---|---|---|---|---|
| `main` pushed with the pre-registration | — | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | 2026-11-26T17:18:44Z | activity log (push) |
| CI green on that commit | run 45866652603 | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | started 2026-11-26T17:18:46Z | Actions |
| tag `prereg-v1` (annotated) | `89ab43c783ab4d9b9963e17b53697621bafcc548` | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | pending: not yet in the events feed | events feed (`CreateEvent`) |

The tag was pushed at 2026-11-26T17:20:49Z by the pushing machine's clock (tagger date
2026-11-26T17:20:47Z, also set by that machine); neither is GitHub's record.

**What ran before the tag.** No program read a clock around the execution of a plan before that
push. Plans of test lengths ran only inside unit tests (the accuracy and property tests of
`tests/`), whose runners report each test case's total wall time: a whole case, dominated by its
O(n²) double-double reference and running many plans of its length, never one plan's run time.
The first program that times plans, the harness's A/A check (`bench/aa_main.cpp`) on train
lengths, first ran after the tag. Test runners keep reporting case times like this in CI and in
local runs; they are not taken to time a length in the sense of `docs/prereg.md` §2.
