# Deviations from the pre-registration

Each entry is its own commit, appended below. `docs/prereg.md` §0 says what an entry contains
and how a deviation is reported.

## 1. Per-length ctest durations of 54 test lengths

**What changed.** §2 says that accuracy tests over test lengths run as one test case, so no
per-length duration exists, and that outside eval mode `ctest` durations never time a test length.
The M1 exit test (`tests/accuracy_test.cpp`, first pushed to `main` at 2026-11-26T17:28:52Z by the
activity log) broke both rules: it gave every 7-smooth N ≤ 4096 its own GoogleTest and ctest case,
including the 54 test lengths in that set (36 testA, 18 testB). So ctest and GoogleTest recorded a
wall time for each of those 54 lengths. The times are in the logs of every CI run from Actions run
45868084040 until the fix, which stay on GitHub until Actions deletes them, and they were in local
build trees (`Testing/Temporary/CTestCostData.txt` and `LastTest.log`). Each one is the time of a
whole case: about 40 plans of that length, each on the four accuracy inputs, plus the O(n²)
double-double reference, which dominates. None is the run time of one plan. Some of these lines
were shown in terminal and CI output during development. None was collected, analysed or used
to plan, fit or choose anything.

**Why.** The test was written one case per N, to keep each case within ctest's timeout, without
checking it against §2. The provenance file then described these case times as not timing a
length, which §2 contradicts. That reading is withdrawn.

**The fix.** From commit `0c2c6d8`, this entry's parent, the 54 test lengths run in one case,
`Exit.TestLengthsWithinTheErrorBound`. A test pins that no test length has a case of its own,
and the test binary aborts if it cannot read the length table. On 2026-11-27 the local copies
were deleted: the build trees' ctest data, the per-commit build logs of the history regroup, and a
review agent's test log. Copies quoted inside the coding assistant's own session records on the
author's machine are left to the author to delete. The CI logs are left as they are, as part of
the record.

**Results it can affect.** None has been computed yet: no planner is fitted (M4), and no test
length has been timed by the harness. A reader of these case times could in principle form a
prior about the relative cost of test lengths before the fit, which could bias choices made in
M4. Every outcome is reported as written, as §0 requires.

## 2. The source of a tag's push time

**What changed.** §0 says that after each push of a tag, its commit SHA and GitHub's push time
from the repository's activity log are added to `docs/prereg-provenance.md`. The activity log
(`GET /repos/{owner}/{repo}/activity`) records pushes to branches only, never tags, so it cannot
give a tag's push time. `docs/prereg-provenance.md` therefore takes a tag's time from the
repository events feed (its `CreateEvent`) when that feed shows one. Beside it, it gives the
activity log's time for the push of the tagged commit to `main`. As of 2026-11-27 the events
feed shows no `CreateEvent` for `v0.0`, `prereg-v1` or `pre-regroup`, so those rows stay pending.

**Why.** The activity log has no record to copy. For `prereg-v1` the evidence that the lengths
and this document came first does not rest on the tag: the tagged commit `533669e`, which holds
them, was pushed to `main` at 2026-11-26T17:18:44Z by the activity log, and CI run 45866652603
started on it two seconds later. The tag only names that commit.

**Results it can affect.** None. It changes where one timestamp is looked up, not what is frozen
or when.

## 3. The project's name in `docs/plan.md`

**What changed.** `prereg-v1` freezes `docs/plan.md`. Commit `4deea4f` ("docs: rename the project
to fft-decision-tree", first pushed to `main` at 2026-11-26T21:08:30Z by the activity log)
changed four of its lines: the title and three mentions of the repository and local directory
now carry the new name `fft-decision-tree`, and two of them say the old name and the date of the
rename. Nothing else in `docs/plan.md`, and nothing in this document or in
`results/prereg/lengths.tsv`, has changed since the tag (`git diff prereg-v1 -- docs/plan.md`).

**Why.** The project was renamed. The edit was made without an entry; this entry records it.

**Results it can affect.** None. No method, length, rule or threshold changed. Later changes to
the plan's schedule, such as the hours re-estimate after M1, go in other files, not in
`docs/plan.md`.
