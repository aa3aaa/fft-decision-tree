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
and the test binary aborts if it cannot read the length table. The local copies were deleted on
2026-11-27. The CI logs are left as they are, as part of the record.

**Results it can affect.** None has been computed yet: no planner is fitted (M4), and no test
length has been timed by the harness. A reader of these case times could in principle form a
prior about the relative cost of test lengths before the fit, which could bias choices made in
M4. Every outcome is reported as written, as §0 requires.
