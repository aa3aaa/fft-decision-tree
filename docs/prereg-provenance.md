# Pre-registration provenance

`docs/prereg.md` §0: after each push of a tag, a start record, an attempt's ledger or a
deviation, its commit SHA and GitHub's push time are added here, within a day and never while an
attempt runs. Times are UTC.

The repository activity log (`GET /repos/{owner}/{repo}/activity`) records pushes to branches
only, not tags. The repository events feed was to give a tag's time, but it lists none here: on 22
Dec 2026 its 300 events went back to 2 Dec and had 62 branches created, and neither `v0.2` nor
`v0.3`, tagged on 4 and 6 Dec. So `.github/workflows/tag.yml`, added that day, runs on each push of
a tag, and the time that GitHub created the run is the tag's:

```
gh api "repos/aa3aaa/fft-decision-tree/actions/runs?event=push&branch=TAG" \
    --jq '.workflow_runs[] | [.name, .head_sha, .created_at] | @tsv'
```

The workflow was tried with the tag `tag-record-test` on 22 Dec: the push began at 12:32:26Z and had
ended by 12:32:28Z, by the pushing machine's clock, and GitHub created the run at 12:32:30Z. GitHub
takes the workflow from the tagged commit, and starts nothing when more than three tags are pushed
at once. So each tag is pushed alone, on a commit that has the file. `prereg-v1` is older
than the workflow: two CI runs give its time, below the table.

| What | Object | Commit | GitHub's time | Source |
|---|---|---|---|---|
| `main` pushed with the pre-registration | — | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | 2026-11-26T17:18:44Z | activity log (push) |
| CI green on that commit | run 45866652603 | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | started 2026-11-26T17:18:46Z | Actions |
| tag `prereg-v1` (annotated) | `89ab43c783ab4d9b9963e17b53697621bafcc548` | `533669eb163cd2e7c9b3e2c6b7c989804b0c4b12` | after 2026-11-26T17:18:52Z, by 17:29:01Z | the fetches of two CI runs (below) |
| deviations 1–3 pushed (branch `m1/review-fixes`, created at `d773d6f`) | — | `afa3c826384174e4a38554ccc72c1206abc0127b`, `eba7a851274978432fdffa692f134311d4332f14`, `9e92edf5e7f86a5e0c2a666c2def5e15fde50d51` | 2026-11-26T23:46:22Z | activity log (branch creation) |
| deviation 1 corrected (where the local copies were) | — | `4805b769130c22e7a25947ea9bbbef79586c2e58` | 2026-11-26T23:49:15Z | activity log (push) |
| deviations merged into `main` | merge `361c0fa2710bdfc685f9344d7f8f58a8c5e823b4` | `d39ab1d521afd110591cc3fbec9cee5197e18b7e` | 2026-11-27T00:09:20Z | activity log (PR merge) |
| deviation 4 pushed (branch `m1/deviation-4`, created at `bea2448`) | — | `bea2448046669535e2d2f103f8f18d206cdee70b` | 2026-11-29T00:55:41Z | activity log (branch creation) |
| deviation 4 merged into `main` | merge `2778f8cc0e1743f167edd9197b2d3977681b660d` | `bea2448046669535e2d2f103f8f18d206cdee70b` | 2026-11-29T00:56:11Z | activity log (PR merge) |
| clock diagnostic 2's page and tool pushed, before any of its passes (branch `m1/clock-diag-2`, created at `eea3090`; not a deviation, but its reading fixes the change deviation 5 will make) | — | `eea3090ff16582ad09cd1a1d0fe7c2edfd6de6b7` | 2026-11-29T16:36:53Z | activity log (branch creation) |
| clock diagnostic 2 merged into `main` | merge `bfc7689559911ed0bff15a52e63ff87ab15e2a17` | `eea3090ff16582ad09cd1a1d0fe7c2edfd6de6b7` | 2026-11-29T23:54:02Z | activity log (PR merge) |
| deviation 5 pushed (branch `m1/deviation-5`, created at `2c9e811`) | — | `2c9e811734161e742e093a3a280e9f772274ef8e` | 2026-11-30T23:38:59Z | activity log (branch creation) |
| deviation 5 merged into `main` | merge `9cdd9a115fe8c507b61b8449722663db0b2d5b46` | `2c9e811734161e742e093a3a280e9f772274ef8e` | 2026-11-30T23:39:35Z | activity log (PR merge) |
| the context test's page (`docs/context-test.md`) and tool pushed, before any run of it (branch `m2/context`, created at `61b1b39`; not a deviation, and the test is exploratory) | — | `61b1b39d75e33f0613fcb4e4e0a3f0cd4f615eac` | 2026-12-02T20:10:24Z | activity log (branch creation) |
| the context test merged into `main` | merge `2a35437b2e6c0e3ea1f5078dc10b976e32eae5a4` | `8f5e62679d72f9fa44b5fa58c593e8490cd5d275` | 2026-12-02T23:38:13Z | activity log (PR merge) |
| deviation 6 pushed (branch `m2/deviation-6`, created at `6ee1010`) | — | `6ee1010726a254145be5b466b45faeb8b6b51f73` | 2026-12-03T03:12:39Z | activity log (branch creation) |
| deviation 6 merged into `main` | merge `964b456b10df0440a1c085400a646417dd63fa47` | `6ee1010726a254145be5b466b45faeb8b6b51f73` | 2026-12-03T04:10:02Z | activity log (PR merge) |
| the pin of B0 (§2, `B0.PinnedTrees`, committed as `36db21a`) pushed with B0 and B1 (branch `m2/baselines`, created at `15b217f`; not a deviation) | — | `15b217ffd2d2a56f22313b2ec9775665740a807e` | 2026-12-03T05:20:13Z | activity log (branch creation) |
| deviation 7 pushed (branch `m2/deviation-7`, created at `3cd337c`) | — | `3cd337cbfbf836bcc79f301297def500b311f7f0` | 2026-12-03T05:24:22Z | activity log (branch creation) |
| B0 and B1 merged into `main` | merge `13db374eba9ff3da20f44512aa85f92ed70a5a42` | `15b217ffd2d2a56f22313b2ec9775665740a807e` | 2026-12-03T05:32:00Z | activity log (PR merge) |
| deviation 7 merged into `main` | merge `2a66311aa447ad671fcefcb3d2a5ced25d6404b0` | `3cd337cbfbf836bcc79f301297def500b311f7f0` | 2026-12-03T05:32:47Z | activity log (PR merge) |
| deviation 8 pushed (branch `m2/deviation-8`, created at `b4e84ba`) | — | `b4e84ba300ce2f8bf7b624fa1763983a4db1f5f8` | 2026-12-03T06:16:08Z | activity log (branch creation) |
| deviation 8 merged into `main` | merge `fd75eb8e94a3a78b7d3d100d6421b665a610f5fe` | `b4e84ba300ce2f8bf7b624fa1763983a4db1f5f8` | 2026-12-03T07:07:50Z | activity log (PR merge) |
| deviations 9–11 pushed (branch `m4/deviations-9-11`, created at `01fcf16`) | — | `1f86c8cd769e7439dc1d805b250c1f2ade9d6809`, `0c957a9ae1c5b96b046c17d69f52eb6c7d39056d`, `01fcf1676925ca64771b5a45c201997805bc6adc` | 2026-12-10T01:17:59Z | activity log (branch creation) |
| deviations 9–11 merged into `main` | merge `a7f196474e03d7320272b5b29bef2f89f2bec293` | `01fcf1676925ca64771b5a45c201997805bc6adc` | 2026-12-10T01:33:54Z | activity log (PR merge) |
| deviations 12 and 13 pushed (branch `m4/session-rules`, created at `a9f4fdf`) | — | `832074f624636827e835cee0852612afdd765cb7`, `f785b02f2cbbfdd44b70034532d8efe84d6e4445` | 2026-12-18T05:15:26Z | activity log (branch creation) |
| deviations 12 and 13 merged into `main` | merge `114698daa3c82e9224c9ca247d339c31beb62783` | `8d96ecf15537c4dc991650533c4c3179294c52fa` | 2026-12-18T05:51:36Z | activity log (PR merge) |
| deviation 14 pushed (branch `m4/deviation-14`, created at `49b31ad`) | — | `d49f4d6ed79c2491a1440b0fb197116ded952356` | 2026-12-19T09:14:35Z | activity log (branch creation) |
| deviation 14 merged into `main` | merge `53cc953081b9a71186d4ac638d1ee336e36dc832` | `ad0609e081997bc6edafbfac250e8b8d59c14de3` | 2026-12-19T23:08:46Z | activity log (PR merge) |
| deviation 15 pushed (branch `m4/piece-flag2`, created at `4b594d7`) | — | `4b594d73d4b49bde773ce4f09d1636108a057a0c` | 2026-12-20T23:17:42Z | activity log (branch creation) |
| deviation 15 merged into `main` | merge `091aa24524c68b573cef26394483b4379311975e` | `4b594d73d4b49bde773ce4f09d1636108a057a0c` | 2026-12-20T23:40:37Z | activity log (PR merge) |
| deviation 16 pushed (branch `m4/piece-load`, created at `63598c3`) | — | `63598c3495f03988fcad531892c720635549f287` | 2026-12-21T00:12:11Z | activity log (branch creation) |
| deviation 16 merged into `main` | merge `69ec3605bb6a97f19730cd571a0c2d15e7482ce5` | `63598c3495f03988fcad531892c720635549f287` | 2026-12-21T03:00:42Z | activity log (PR merge) |
| tag `tag-record-test` (annotated), a test of the `tag` workflow: it freezes nothing and is none of §0's tags | `0569dd711bfec156550ab114d139c29f9ef51877` | `c10d5e1fcc9bd6ea989bac6415d2e3c6e30d0f42` | 2026-12-22T12:32:30Z | the `tag` workflow's run 51058292323 |
| deviation 17 pushed (branch `m4/part-battery`, created at `eccee20`) | — | `eccee201e1973b9039ff0b3a1b17bdf8e954fa8f` | 2026-12-26T09:44:16Z | activity log (branch creation) |

**When `prereg-v1` was pushed.** At 2026-11-26T17:20:49Z by the pushing machine's clock (tagger date
2026-11-26T17:20:47Z, also set by that machine); neither is GitHub's record. What GitHub has is the
log of CI's job `lint`, which fetches every branch and tag. Its runner, a machine of GitHub's, wrote
in run 45866652603:

```
2026-11-26T17:18:52.7303419Z [command]/usr/bin/git -c protocol.version=2 fetch --prune --no-recurse-submodules origin +refs/heads/*:refs/remotes/origin/* +refs/tags/*:refs/tags/*
2026-11-26T17:18:53.1620368Z  * [new branch]      main       -> origin/main
2026-11-26T17:18:53.1622259Z  * [new tag]         v0.0       -> v0.0
```

and in run 45868084040, the next one:

```
2026-11-26T17:29:00.8135548Z [command]/usr/bin/git -c protocol.version=2 fetch --prune --no-recurse-submodules origin +refs/heads/*:refs/remotes/origin/* +refs/tags/*:refs/tags/*
2026-11-26T17:29:01.3478870Z  * [new branch]      main       -> origin/main
2026-11-26T17:29:01.3480722Z  * [new tag]         prereg-v1  -> prereg-v1
2026-11-26T17:29:01.3482365Z  * [new tag]         v0.0       -> v0.0
```

So the tag was not on GitHub at the first fetch, and was there at the second. The lines are copied
here because GitHub deletes a run's log after 90 days. The row said "pending" until 22 Dec 2026.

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
