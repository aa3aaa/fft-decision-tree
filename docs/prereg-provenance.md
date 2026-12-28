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
| deviation 17 merged into `main` | merge `82c418dd10850f80a25e4a6f726cecbbfe370e33` | `eccee201e1973b9039ff0b3a1b17bdf8e954fa8f` | 2026-12-26T10:02:29Z | activity log (PR merge) |
| step 1 of the model freeze merged into `main` | merge `ee420ba3a59926ef7d63428eb0ce78b27eedb55d` | `13a89bbf94b98958864eee9c122e9a159dcb3502` | 2026-12-26T11:29:50Z | activity log (PR merge) |
| step 2 of the model freeze (the accuracy file) merged into `main` | merge `c031d41a90dbcb93f23619a9eac526967c588f5e` | `44b24cfa929df1abd98b1f503cee9c20ddf79d8d` | 2026-12-26T13:05:05Z | activity log (PR merge) |
| the S slots' list and `builds.tsv` (steps 2 and 3) merged into `main` | merge `6c6293840b0c82d9af29159f6c2398ba2dd0f153` | `89a80b94aedc9680a1118f9b0e33293f67775041` | 2026-12-26T13:37:26Z | activity log (PR merge) |
| deviation 18 pushed (branch `m4/deviation-18`, created at `7e6b63c`) | — | `7e6b63c0cc048b5ecbf46f51ed9707c68a753946` | 2026-12-26T14:40:49Z | activity log (branch creation) |
| deviation 18 merged into `main` | merge `a1ee076a9e747d586f49418769f5f3785ee8362b` | `a2ac6376cd4166b3b8fbe87d9ea97c6c5c38829f` | 2026-12-26T15:00:30Z | activity log (PR merge) |
| tag `model-v1` (annotated): the model freeze | `be192e1d811720bf0a1d79314b6be53510caa831` | `a1ee076a9e747d586f49418769f5f3785ee8362b` | 2026-12-26T22:06:41Z | the `tag` workflow's run 52015660776 |
| deviation 19 pushed (branch `m4/deviation-19`, created at `8f181db`) | — | `8f181db91ed4386e83c90ff09427fc39a0e16ae2` | 2026-12-26T22:46:09Z | activity log (branch creation) |
| deviation 19 merged into `main` | merge `0a5507b051cc4be4dde435d4a1588d1536579f27` | `c01941b797abe28f82b5cd772cda3c7bef9bf5fe` | 2026-12-26T23:04:50Z | activity log (PR merge) |
| deviation 20 pushed (branch `m5/deviation-20`, created at `b39074e`) | — | `b39074e9ecbb382e4bd28a27fa1dd029d40d3dc7` | 2026-12-28T00:40:29Z | activity log (branch creation) |
| deviation 20 merged into `main` | merge `649146d669a5a4d6402bc5d15a28aaee5a651ed0` | `de3a81cabfe21dc42820015c67bd3650ba2be0c7` | 2026-12-28T00:56:05Z | activity log (PR merge) |

**The rehearsals' records.** Each rehearsal attempt's start record and files, pushed by the launcher
to `rehearsal/<series>/<slot>`, with the times from the activity log. The rule above covers them
too, and it was missed: these rows were all added on 26 Dec 2026, so only the last three pushes
(E0-11's files, and both of E1-12's) have theirs within a day. The times are GitHub's own, so the
delay changes none of them.

| Attempt | Start record | Pushed | Its files | Pushed |
|---|---|---|---|---|
| `r1` S1-1 | `b8e3b0c6051a26683330ba10948a81b740951dc0` | 2026-12-20T15:03:13Z | `c1785923f908ce0c97966e573ebb7f6c0494df5a` | 2026-12-20T16:10:23Z |
| `null1` S1-2 | `c9f5db7e42e930c9ead85ea92ad98fb33dae5bc2` | 2026-12-20T16:25:38Z | `cc787f30c4804cbde157bf0ede2999c3f7f102f8` | 2026-12-20T17:41:17Z |
| `r1` E0-3 | `2615e3bdc4df73c138af8fbf19459248f7570d84` | 2026-12-20T17:52:27Z | `5aaafb934a9399640d8c6c93c1e758e6560a1dad` | 2026-12-20T18:27:01Z |
| `r1` E0-4 | `4d3a92158a8114f7670e1d61287281a5a6e40ec9` | 2026-12-20T18:27:09Z | `96a8cbd961745df4adb10b96507c3e0b951cef87` | 2026-12-20T20:35:36Z |
| `r1` E0-5 | `7540b8fa206834b129ca469b38ca2891615b2b6d` | 2026-12-22T14:09:26Z | `4c760791372f875be12a9cd2c0e204b573ebb81c` | 2026-12-22T16:47:27Z |
| `r1` E0-6 | `6d7c129796763f8f31cc5445930678dd03ece5e2` | 2026-12-23T07:59:05Z | `4bd5a7376b8acd7086951770dc4563a40c27f11a` | 2026-12-23T17:16:16Z |
| `r1` E0-7 | `deb2369c4893cb2515a4cb776dca569890c978dc` | 2026-12-23T17:16:24Z | `16b5c63fd6c0b6dd7c4acae8280c4b66115466ad` | 2026-12-24T01:33:43Z |
| `r1` E0-8 | `7670c7ffa5939f30980885487da017872e228282` | 2026-12-24T14:51:58Z | `d9cf8a8de09480e02737c36a0ed830d27dddc832` | 2026-12-24T17:56:24Z |
| `r1` E0-9 | `ccb0674879432a51d3f2255af258f0f188b86f15` | 2026-12-24T17:56:31Z | `6782643ef6789fa9ff9acd72dcb907feba7d964c` | 2026-12-25T02:28:31Z |
| `r1` E0-10 | `3bb75dc6a28831ad748d6b9849105de6f86c1831` | 2026-12-25T02:44:42Z | `4baeed3afd7bd9278b53610751debd36613701b4` | 2026-12-25T06:32:48Z |
| `r1` E0-11 | `a6b25fdf14f77c16eabde018eb495af16453b1f1` | 2026-12-25T07:22:09Z | `6854ddbdb2409ee2331b0a0d97de38bb64c84c06` | 2026-12-26T04:42:57Z |
| `r1` E1-12 | `dba05f0e419f6adc3d757123b717abf7c14a1be4` | 2026-12-26T05:03:58Z | `f9aa2c146a83abcd8769c8662aca9d545bd3fb96` | 2026-12-26T06:14:20Z |

**The evaluation's records.** Each attempt's start record and files, pushed by the launcher to
`raw/<slot>`, with the times from the activity log. `eval/provenance.py` writes these rows from
GitHub, and checks the ones already here against it.

| Attempt | Start record | Pushed | Its files | Pushed |
|---|---|---|---|---|
| S1-1 | `525f910f0e5672162fd875f5399f1f0a83dd8305` | 2026-12-27T17:40:19Z | `9f7a7d5a0e9d3608eeb38536c86ffe194de74297` | 2026-12-27T19:39:26Z |
| S2-2 | `6e7fee7203f18e210ec9936d73a23e71d9516a71` | 2026-12-28T14:22:16Z | `bded1a14b9451481248f706690e7ac703cbe1ef7` | 2026-12-28T15:15:42Z |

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
