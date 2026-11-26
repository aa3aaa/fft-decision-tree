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

**What ran before the tag.** No program that times one plan's run had run before that push: the
first, the harness's A/A check (`bench/aa_main.cpp`) on train lengths, first ran after the tag.
Other programs did read a clock around plans of test lengths during M1 development. The four
lowering self-tests (`tools/lowerings/lower_*.py`) timed groups of plan executions in the Python
model and printed each group's seconds, until commit `1b76016` removed the clock. Test runners
report each test case's wall time, and the M1 accuracy test had one case per length, test lengths
included, which `docs/prereg-deviations.md` entry 1 records. Plans of test lengths also ran,
untimed, in the load and fuzz corpora. None of these times is the run time of one plan, and none
was used to plan, fit or choose anything. When these runs began, relative to the tag, is not
recorded.

**The rewrite of `main` on 2026-11-27.** The three commits after the pre-registration commit were
replaced, by the author's decision, with small commits grouped under merge commits, one group per
piece of M1, so that a reviewer can follow M1 a piece at a time. Nothing up to the pre-registration
changed: `533669e`, `v0.0` and `prereg-v1` name the same objects as before, so the rows above still
hold. At each of the three old commits the new history has a commit with a byte-identical tree.
Author dates are the originals and committer dates are the rewrite's. The old history stays on
GitHub under the annotated tag `pre-regroup` (on `b3da4178c391`), pushed in the same atomic push as
the new `main`, and a git bundle of it is kept outside the repository as a second copy. The old
commits' CI runs stay in the Actions list.

| Old commit | What | Its CI run | New commit, same tree |
|---|---|---|---|
| `9e6c68ed8cfe` | M1: format, verifier, executor, codelets, planner | 45868084040 (success) | `879867ffa968` |
| `9c879e4657d7` | rename to fft-decision-tree | 45896039037 (success) | `b92608eada18` |
| `b3da4178c391` | A/A harness | 45896962689 (success) | `e784b8469b24` |

The force-push of the rewritten `main` (`b3da4178c391` to `e784b8469b24`): 2026-11-26T22:47:58Z,
activity log (`force_push`). Each of its 36 non-merge commits was built and tested on its own
before the push, and each of its 12 merge commits has the tree of the branch tip it merges.

The tag `pre-regroup` (annotated, object `3a340b7c8dbe`) was pushed in that push; its server time
is pending, as for `prereg-v1`, until the events feed shows it.
