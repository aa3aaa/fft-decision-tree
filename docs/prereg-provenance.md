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
| deviation 21 pushed (branch `m5/deviation-21`, created at `c22e52a`) | — | `c22e52ae138341b15f2ffaaec6607559194ba22b` | 2027-01-01T06:24:01Z | activity log (branch creation) |
| deviation 21's fix of the launcher pushed (branch `post-freeze`, created at `7c6c75a`) | — | `7c6c75a5d0c4b8db21af54bb9da502347c5fbd4a` | 2027-01-01T06:24:16Z | activity log (branch creation) |
| deviation 21 merged into `main` | merge `75086757f25973be82a3b2a683f20e3b9001f53b` | `fb5b7b787bd43a7888c5cad0ba01f410fbeb61b7` | 2027-01-01T06:45:40Z | activity log (PR merge) |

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
| S3-3 | `727728dd35403797f274ad4a734d32e473a2f47f` | 2026-12-30T14:09:13Z | `b336b2bc3afe344d49da8fd9c15cbbf4bd2d4dcc` | 2026-12-30T15:55:04Z |
| E0-4 | `2c011e933557f7427ed87e7f1f7515ed7b8302de` | 2026-12-30T16:10:58Z | `8ff1fea03324eff319b85989d26ab9053cb99dc1` | 2026-12-30T16:12:22Z |
| E0-5 | `e9dc117d4f6bf2119a3d588c079905b3d14aa781` | 2026-12-30T16:12:30Z | `53015592640be68b373f5a056b025f4222b4a072` | 2026-12-30T16:12:37Z |
| E0-6 | `8b6352f2a77d130e2ca0f51df65e5fbdc32b00b6` | 2026-12-30T16:12:45Z | `6e37e2d6855e6d5a6cf3aa43a250afd927dadcc2` | 2026-12-30T16:12:53Z |
| E0-7 | `74a6d5de381ca4fa71ad4ef68ff905339f1877f1` | 2026-12-30T16:13:01Z | `614f7802a5b25c20132a655d78fa7b2b2ddfa5ca` | 2026-12-30T16:13:10Z |
| E0-8 | `9515e485e24bf460415afcd627ae7d291535ca75` | 2026-12-30T16:13:17Z | `f51af64a9a50aa817dd5b5588b3c3621f2ccb76d` | 2026-12-30T16:13:26Z |
| E0-9 | `b084b2cf3772f124b380b606e44c3e02ca0dacb4` | 2026-12-30T16:13:34Z | `ed271c908f4058acbf2b03ed94ee33d418c3f7be` | 2026-12-30T16:13:44Z |
| E0-10 | `e962e8d9685156b495c29221d689122b55688fc7` | 2026-12-30T16:13:52Z | `4a7e4749dd1d3e4c9cd81adc4c65fc686697a393` | 2026-12-30T16:14:02Z |
| E0-11 | `952fa48154d1c6956ce9114428b9d7101975b1ee` | 2026-12-30T16:14:11Z | `dd7893b6b35d3dc05f33cef26814a1a2c9706014` | 2026-12-30T16:14:27Z |
| E0-12 | `198c430c0377add3c4c2b8992967e11d616319e3` | 2026-12-30T16:14:34Z | `b1d135b026742de15195a342894986af6656ddab` | 2026-12-30T16:17:08Z |
| E0-13 | `f7f5794c475375d25060a4ba8fac45975e728147` | 2026-12-30T16:17:16Z | `5a55c19c9366e5803cee402dd575ce4cc00a4a00` | 2026-12-30T16:17:28Z |
| E0-14 | `e8c9077e033753992bec02aed72af0c1a22316f4` | 2026-12-30T16:17:36Z | `ac0cc97e91d4572ee7f3493e01b136b5027a5b90` | 2026-12-30T16:17:49Z |
| E0-15 | `a94095537638a6e8d197dcd884fddf1342be093a` | 2026-12-30T16:17:57Z | `50958847746d1b9c17ba6e1c05ec1a723f962606` | 2026-12-30T16:18:06Z |
| E0-16 | `805080031331e8acb1679ef4a73236d24d95de09` | 2026-12-30T16:18:14Z | `693c6721522e02333becc744f22d5bf7654df092` | 2026-12-30T16:18:25Z |
| E0-17 | `fbd200e99f8e0a41603194160bad0a21e7d3a210` | 2026-12-30T16:18:33Z | `00d22021e21c304d44da2a06f7c9288f68eae9f6` | 2026-12-30T16:18:44Z |
| E0-18 | `13e89eda56e738a357606ae998a357d0ccea6455` | 2026-12-30T16:18:52Z | `57cb23831e6c10bc34771818a2cec0d73f49ba1b` | 2026-12-30T16:19:05Z |
| E0-19 | `e32947046ac8e7bbf9887c432d7b1f41c29609ea` | 2026-12-30T16:19:13Z | `b677a8048d22dbb5f7fc19539cdf145fa1f3fd23` | 2026-12-30T16:19:24Z |
| E0-20 | `d4b45ea2e0f25c138533641fea020f9564ed4236` | 2026-12-30T16:19:31Z | `6d1c340367af97fd1480e2800440ab99803e6104` | 2026-12-30T16:19:43Z |
| E0-21 | `ca9855ba3e3e5577c83cdc247cd79e834e3acd65` | 2026-12-30T16:19:51Z | `41fd088d125d63d6ca0be5a88a4f350445335278` | 2026-12-30T16:20:11Z |
| E0-22 | `6c096a27aa94d5e13c38350ccf31ab9691f222d4` | 2026-12-30T16:20:19Z | `81826b545978dcd7e085804fb400a988a8ba830a` | 2026-12-30T16:20:32Z |
| E0-23 | `a9d3f809adbc5df1523dbef7056bb2e5024139a9` | 2026-12-30T16:20:40Z | `c366573213c06e8c6a7856dc78734f03d4b181a1` | 2026-12-30T16:20:48Z |
| E0-24 | `845e4573d2ac71517286254a34fcaf8677beef43` | 2026-12-30T16:20:56Z | `154429630e3f5f9dbbe951e858940cb6d5bc7c47` | 2026-12-30T16:21:17Z |
| E0-25 | `9ddb7c11ad3262183dc722192a06badd5a75d64f` | 2026-12-30T16:21:24Z | `fbe808cca488cba64c8d39fb937297ad7bf47749` | 2026-12-30T16:21:30Z |
| E0-26 | `d729d37103097f7a90810f2f5545bd995c4149f9` | 2026-12-30T16:21:38Z | `b5f1eb15633397c44dc0cd9f9c4cb3d92a3486dd` | 2026-12-30T16:21:54Z |
| E0-27 | `274c442b99d088fb9c364406f8de8503f9371547` | 2026-12-30T16:22:02Z | `1ad5c84ee8bd587795e0b6f679a81c3bc3e331de` | 2026-12-30T16:22:21Z |
| E0-28 | `d55b68871773345fa203697cefb46bd305da037b` | 2026-12-30T16:22:30Z | `3cf4bd4756ead07b89588ad3b3347dbfaa6b357c` | 2026-12-30T16:22:46Z |
| E0-29 | `f9b988fac8c6c3cbd870f2bd84e60c6032e5e368` | 2026-12-30T16:22:53Z | `9d78cfad8bc317f4444d14ac9ff3cb74de6dbb85` | 2026-12-30T16:23:09Z |
| E0-30 | `4c7dcb1e82fdbb1e18a9276ea2f4e34c6246ed15` | 2026-12-30T16:23:17Z | `1ed2861307f1961a74dfe011e84fa714edb83ffb` | 2026-12-30T16:23:36Z |
| E0-31 | `99064d78fc33e4c60ea8635e9f0ae66ace026415` | 2026-12-30T16:23:44Z | `ce6e111424d91c20d034980f2ebce2ac60a367c5` | 2026-12-30T16:46:51Z |
| E0-32 | `634976ded9c9d480feb6b529afe462d61c151086` | 2026-12-30T16:46:59Z | `bdfe6258801ca8dbb9bc1c4d9cbbf1c960c67881` | 2026-12-30T16:47:16Z |
| E0-33 | `c099c501b70af40347bf96c67bb209d430888f42` | 2026-12-30T16:47:24Z | `fa24b9665357ec5a6414d57e5ba6939661454ae1` | 2026-12-30T16:47:40Z |
| E0-34 | `e8e7752f1eb3f84613472553f61a20474d40bd69` | 2026-12-30T16:47:47Z | `79425a24b552c205ab5d48ae3e024307a4dc5595` | 2026-12-30T16:47:59Z |
| E0-35 | `199c6c4da8395b76b80aa916ce6f5c18ef9f8f6f` | 2026-12-30T16:48:07Z | `ac65ac60b5fcd8055c9164f94497807d937dc116` | 2026-12-30T16:48:30Z |
| E0-36 | `75d9e34e45d25d405c0eda6884cc1f0b9ddbebcf` | 2026-12-30T16:48:37Z | `314684c24348463e74587d09fc1aed1119cc60eb` | 2026-12-30T16:49:02Z |
| E0-37 | `9ebb3b671bb83ac355d30e10dd9de2f0d6cd02a1` | 2026-12-30T16:49:10Z | `dad8dfbdc89ed9ad959f7afc2677fb59ef64686a` | 2026-12-30T16:49:25Z |
| E0-38 | `8b2bda47d6790653edb4150e7d2dfb1179c97bbd` | 2026-12-30T16:49:33Z | `bcca26d7a43af0a1e2dbb6c648c964ec8ddaa9b7` | 2026-12-30T16:49:49Z |
| E0-39 | `b63470af1b9d4b6347c333cbb01a9173eaa304b8` | 2026-12-30T16:49:57Z | `c66e0f36543a5f216173f2160ca796b2efcabf05` | 2026-12-30T16:50:40Z |
| E0-40 | `4b4ade56aec0cdd0df2d93265964deac64caadb6` | 2026-12-30T16:50:48Z | `297ce6741b4b1131577cafc47f9cb7d9d4be7c6a` | 2026-12-30T16:51:42Z |
| E0-41 | `7dd5b3b8c6fce367eabde75a5dc74309dd46120d` | 2026-12-30T16:51:50Z | `9264a2631141fdedc35adfbc060f88fad86d1bb9` | 2026-12-30T16:52:09Z |
| E0-42 | `c01bdaa17528516488e3f563eaeac57f43939c2f` | 2026-12-30T16:52:16Z | `721496374d9a072a9ea468c0dcbace0a072dd564` | 2026-12-30T16:52:31Z |
| E0-43 | `631f94b2c256e920f74d847eb1c687876d3ff5c9` | 2026-12-30T17:12:00Z | `386773dc49a6e4480ab5ca335408a63e94e0a97d` | 2026-12-30T17:12:11Z |
| E0-44 | `cae6527629b58fc180a039b91ce5366e98e1cb13` | 2026-12-30T17:12:19Z | `bdc9bd2405e2fc9f67817766f632ad36cecd8967` | 2026-12-30T17:12:39Z |
| E0-45 | `908864b45b39125a28c7b5412da256f8af849663` | 2026-12-30T17:12:47Z | `943cfd23d4f5da36a570245539cc2e13448d9eea` | 2026-12-30T17:13:20Z |
| E0-46 | `a1cbe92ce76f028dfd0f6da24900c28b1e4f0529` | 2026-12-30T17:13:28Z | `98ab3c4783300cffd378b03540b4d6420e40b9ba` | 2026-12-30T17:13:50Z |
| E0-47 | `cd54a041714728301ececcf1c904b99bf99a762b` | 2026-12-30T17:13:57Z | `9420cc56a2d94d403529a08580aaad57976db015` | 2026-12-30T17:14:21Z |
| E0-48 | `31efd898337d875906aae2d7b3443ec59dafb068` | 2026-12-30T17:14:28Z | `e55f953f3e39b3978295ac2ca1606a7d323c2897` | 2026-12-30T17:14:47Z |
| E0-49 | `6c5e1c8d62f940a6aee0bd35746379a9a1e6487d` | 2026-12-30T17:14:55Z | `fb9a875518b28c8ccdcf34c6912a769b4120fa45` | 2026-12-30T17:15:17Z |
| E0-50 | `c2fc964a018ea93a8cc10627a8540b055cb4e1b3` | 2026-12-30T17:15:25Z | `e05af9a0a1441d6dceff6d4685495284e7c775f2` | 2026-12-30T17:16:52Z |
| E0-51 | `1593e05dc142a0db1d8fce016c0778c21644a8fd` | 2026-12-30T17:17:00Z | `32468b1bef77da01ca74b87d0ee6db6251a9d574` | 2026-12-30T17:17:23Z |
| E0-52 | `90405c0917e6c57a990df8df28c20f299d321b5a` | 2026-12-30T17:17:31Z | `c108c61407a002db266b5de6a33200b1045ff876` | 2026-12-30T17:17:59Z |
| E0-53 | `e2b1dd52bb810a275100799c913ba27abee83fba` | 2026-12-30T17:18:07Z | `c6b5c7291e8eb0fb6fe40b1395ac778b9ae751f4` | 2026-12-30T17:18:18Z |
| E0-54 | `5bb9b3f936f91ae8c747ee96b73d4b334cdc68ce` | 2026-12-30T17:18:26Z | `ca4299b43e62d443b26c0c49a2d78755950104b3` | 2026-12-30T17:18:39Z |
| E0-55 | `46e56d04b8174bd3196eb551d16ae4f7ac5895e0` | 2026-12-30T17:18:47Z | `6019fabd3eb605e698601b18085b92f4e23bcce5` | 2026-12-30T17:18:55Z |
| E0-56 | `7402a1acd31c33c997305e173320294995e5c9dd` | 2026-12-30T17:19:03Z | `972be33d18d65cff7fbb89ad0c257b01afe91d4f` | 2026-12-30T17:19:14Z |
| E0-57 | `eb82ca9085d00117b828e3c45eb82395e5934cbb` | 2026-12-30T17:19:22Z | `4dbe54f1113ba4184d58320212fc7c65fe283e03` | 2026-12-30T17:19:45Z |
| E0-58 | `473f318f78f3f4929eb9ebcc30c9911db96c0796` | 2026-12-30T17:19:53Z | `beaf0243a06125821ca81a55c8c3b9f2a72b764e` | 2026-12-30T17:20:19Z |
| E0-59 | `02ff6b4c57685ba460bd2899a0c9bd0391a5efa3` | 2026-12-30T17:20:27Z | `912f130a0ea46b8faa5b431bf625a235428f1cd1` | 2026-12-30T17:20:50Z |
| E0-60 | `a0f4ccf285e0f08471be9e8c10101e62a7cd77bb` | 2026-12-30T17:20:58Z | `b51adb3b06ccce91e7b69000fcfee300a36ef4e7` | 2026-12-30T17:21:49Z |
| E0-61 | `fc2ffda0874bcd01618ad908b95fe09a95e81b1f` | 2026-12-30T17:21:57Z | `4857e9db762acf3006888d1b65f6246eb832aa68` | 2026-12-30T17:22:25Z |
| E0-62 | `a1803d1bebdf15c0ab022943087c7f042cd67660` | 2026-12-30T17:22:33Z | `113240ca3572ab77edddfe7de638369a49e823a9` | 2026-12-30T17:23:00Z |
| E0-63 | `78a0cd4275030c55b7030082a193e0d31f961933` | 2026-12-30T17:23:08Z | `a38c0e85b108c3df487ad7c0d4dcc84266a88c84` | 2026-12-30T17:23:25Z |
| E0-64 | `484343dd4c6c25bb4aa89f758fe401557c02f126` | 2026-12-30T17:23:33Z | `ee320c421949ac7fd63be069b72eef2092646594` | 2026-12-30T17:23:53Z |
| E0-65 | `23c54aa51b1cd97b0462f56567bb8553483cec9c` | 2026-12-30T17:24:01Z | `4a181d3aed65e7f4873cbe5811cfd57fcdc90ac0` | 2026-12-30T17:24:34Z |
| E0-66 | `f70a505a97a1de8805a653eaef280d1036126e06` | 2026-12-30T17:24:41Z | `68d4addee93bf5100b2fb294bef71d34efce43b9` | 2026-12-30T17:24:53Z |
| E0-67 | `a06b9be7758de79a4487cda76f98a6b63539a7a3` | 2026-12-30T17:25:01Z | `6f03c64857c0a0e1c0628d5e0d48118e6b390ded` | 2026-12-30T17:25:51Z |
| E0-68 | `096abd67dcc6df33f186dd08be885312dfd4a6fb` | 2026-12-30T17:25:59Z | `23c60829a39b6218abb86758a48ebd77df1d3d52` | 2026-12-30T17:26:38Z |
| E0-69 | `491c16880cf95d80f892ae987c07d16a672dd075` | 2026-12-30T17:26:45Z | `07999eb77a2120bc9bc401f614f30ac2a268923e` | 2026-12-30T17:28:09Z |
| E0-70 | `7c7585724b53f00ff1ad4e3b6c3dc8e78fce762b` | 2026-12-30T17:28:18Z | `65f893e3377452b61d08c4ff31b5ed6f682d94ff` | 2026-12-30T17:28:56Z |
| E0-71 | `114f439cf4d45720337801b0695fa0360250a5db` | 2026-12-30T17:29:03Z | `ba90b0e9d47d97ed915cff3370a6a106aacd0eb0` | 2026-12-30T17:29:23Z |
| E0-72 | `c94739f327306a0e990eb3e5ff213ef74db37970` | 2026-12-30T17:29:31Z | `f78f55b90761d3261cff76edd5378e8bf64a0d0d` | 2026-12-30T17:30:23Z |
| E0-73 | `ba49ccd23b87c6b9669ad56aab3670c716723481` | 2027-01-01T08:48:37Z | `4ac66ed6abea0bc7331ca3d85bd8838a87b4ab86` | 2027-01-01T08:49:53Z |
| E0-74 | `e505195d81883f6faf912180a7046bec5c3a5e5d` | 2027-01-01T08:50:00Z | `09697b3a39b7ea7623686baba1fac4f2cae6a8b8` | 2027-01-01T08:50:08Z |
| E0-75 | `828388365365cd84b5b54e65fbd8d8a20e5a86dd` | 2027-01-01T08:50:17Z | `4c88b03094b3ecd510c68c508e8e12f33cad602a` | 2027-01-01T08:52:28Z |
| E0-76 | `fc3b47fcff4ffb4e3d9a161fa296db3b66a54bd2` | 2027-01-01T08:52:36Z | `fd36fe39c9abb8fda536678ef1d98945c69e660a` | 2027-01-01T08:53:50Z |
| E0-77 | `1ac706e0fa3f48814b5c2ed3096d5b506d48cf7b` | 2027-01-01T08:53:59Z | `ccec07af72aec2d6cc871afb6870369e0ad12439` | 2027-01-01T08:55:30Z |
| E0-78 | `fbcc6efcb5e53e412d94b8514331c0b0196c91f2` | 2027-01-01T08:55:38Z | `32fb3741061e1a94d75846d6fec1c49ede82e5a6` | 2027-01-01T08:56:32Z |
| E0-79 | `87538e3ba755f397a9535fe41c51cc77d5a128f6` | 2027-01-01T08:56:40Z | `273a7e5ee9b6776de239f8188dbc6aab2dc93aeb` | 2027-01-01T08:57:31Z |
| E0-80 | `ced8f0940d6cd1be6b5b246b4b2b8363a5885769` | 2027-01-01T08:57:39Z | `e8355132665e4f77d8d9d86fe75278d1bd7f2844` | 2027-01-01T08:58:06Z |
| E0-81 | `89204cb574f3bb0c30f8b9a153fe73b59758ab63` | 2027-01-01T08:58:14Z | `0805e0815b6f459c4a6e2f849217d78227f973b1` | 2027-01-01T08:59:04Z |
| E0-82 | `f2fc750df04ccc33bc4cfe269ddf7580c1c90f1e` | 2027-01-01T08:59:12Z | `edd463269b4ee9d0a82ab736bd97bee1b50c8104` | 2027-01-01T09:00:46Z |
| E0-83 | `748c06ad4e9c9b8aa55064035adf2931b1bdbc0f` | 2027-01-01T09:00:54Z | `5198f720de73631232a65a9b5b01f5dfb55f6d06` | 2027-01-01T09:01:21Z |
| E0-84 | `68102524dec6d6a66474ab6f0ac1a58bc94b10fe` | 2027-01-01T09:01:28Z | `411ce11a49e12bf142a678d3c2c8685e5fb66f46` | 2027-01-01T09:02:32Z |
| E0-85 | `bcfd97363db6ad29d8ca2cad2f95a566f4864642` | 2027-01-01T09:02:39Z | `67ef808fbe8f34510539de0a59055c7d874d4823` | 2027-01-01T09:03:07Z |
| E0-86 | `9836a63235f2499b94cd33d802fa6f8c5c33dcea` | 2027-01-01T09:03:17Z | `016ea321378c9c32d8ee14877b938130d62bf3f9` | 2027-01-01T09:06:04Z |
| E0-87 | `50e55f0e8583c506da1d34809a8f9db54bcbbe4c` | 2027-01-01T09:06:13Z | `0b2bf514d4e947af4586fe6bc09e8fb3cb8eb40c` | 2027-01-01T09:07:05Z |
| E0-88 | `52dbb52c0cd56d75a518750f8fbb99e2d10f2843` | 2027-01-01T09:07:13Z | `7f5c62d37297a5aec8efd22a549c7ca8ef7c694c` | 2027-01-01T09:08:09Z |
| E0-89 | `abea3f6a7d48806224e43c7c55d0bd8ebf69ea2b` | 2027-01-01T09:08:17Z | `bb5e292402e41d1ee61d4fd3887e7d5979340c92` | 2027-01-01T09:08:35Z |
| E0-90 | `1510f69a68c9a1af516aeb57319251117afc962d` | 2027-01-01T09:08:43Z | `eceb51435fec11be11039feb41446af10abdb742` | 2027-01-01T09:09:31Z |
| E0-91 | `b9b3ece2acd8d345f7cb43cdc17bf549b07481b7` | 2027-01-01T09:09:39Z | `9116770419240f5124b5dd6c99f1deab679fe14c` | 2027-01-01T09:10:53Z |
| E0-92 | `c0e0479bf5c8a309731c8cd33a75001c0e83e2da` | 2027-01-01T09:11:02Z | `5d0146193cbf6d8c9a113b31215c8c29a9276f6a` | 2027-01-01T09:12:47Z |
| E0-93 | `2c0c824a124a0db189fd72d843da218755a50dba` | 2027-01-01T09:12:55Z | `02dbc5bbeac1bfdea234ce8bdfc5a701958d08ff` | 2027-01-01T09:14:57Z |
| E0-94 | `6bc27c3fc286cd02daed22e366e988e888a24041` | 2027-01-01T09:15:07Z | `8e3a58be25c141a06dff962eca922aa5852b9931` | 2027-01-01T09:17:17Z |
| E0-95 | `9bd7210ae2c7ff002a220258f27acbc3b14fe536` | 2027-01-01T09:17:25Z | `c149701cd9e3a5e3a4b71abb3aecb8553e578113` | 2027-01-01T09:17:34Z |
| E0-96 | `36d5a94368c7c870d0681dc26a15491db0bd3a4d` | 2027-01-01T09:17:45Z | `15c4d277490ba3a799e0593c0e4e0f762b38320a` | 2027-01-01T09:19:52Z |
| E0-97 | `e82dfcf006ddee19d14cb3ba26d2189a4361a9a9` | 2027-01-01T09:20:03Z | `bc1ecb67b14ea1dd295271ed22d2a1f15b26afec` | 2027-01-01T09:21:57Z |
| E0-98 | `56c9544c4873e13dd1b215c03afd59f4ac96825c` | 2027-01-01T09:22:07Z | `b366a7fd552c02815246776adf060100b1ef46d7` | 2027-01-01T09:24:13Z |
| E0-99 | `c68b919ed42a95176ae0016baa57bea008353709` | 2027-01-01T09:24:21Z | `7a3ff03ec13d90a42f57503876f397e9e21968d5` | 2027-01-01T09:26:22Z |
| E0-100 | `f735ec945c63c81a8257f9d83f8c93bbb62b7307` | 2027-01-01T09:26:29Z | `179ab8f2d6d45ac47f7b2af7ae87dfca22ff5b93` | 2027-01-01T09:26:59Z |
| E0-101 | `d2b47f8c985f1136914d8366cf277d907fd51909` | 2027-01-01T09:27:10Z | `c3eb3a2e74fab2663cc1f9123a636d41ae65daff` | 2027-01-01T09:29:53Z |
| E0-102 | `cc7b064fc0693684b2ed3e0213723e5acda76579` | 2027-01-01T09:30:04Z | `d65fedd837be95760270093f71654b3cbe888178` | 2027-01-01T09:33:46Z |
| E0-103 | `82b574ef3347fcbb85b6747ec51dc64bb18b1c6f` | 2027-01-01T09:33:55Z | `bccb8ca8b397dbd3ac4b0758bb027bd7d5b84a63` | 2027-01-01T09:36:07Z |
| E0-104 | `3c1ffa47a13e6320b10cd2cc6abbee2cc4ad4f6b` | 2027-01-01T09:36:14Z | `ad6743b39de5b9af0bb05df42e2b4e5eb70bdb09` | 2027-01-01T09:37:16Z |
| E0-105 | `3bbd2104826942d23b7a17288111c6b424dc0ee9` | 2027-01-01T09:37:23Z | `ed7e0c19140d291a4c1d5315616671ab55491128` | 2027-01-01T09:37:59Z |
| E0-106 | `2aaba996ad305655678edc64dc88cefccda2ce86` | 2027-01-01T09:38:09Z | `76e501c37f9885a406c583011d0b650c453f89fa` | 2027-01-01T09:40:56Z |
| E0-107 | `13dd4ab3f386ec2ec5c3e2eede25b96a8285d8bb` | 2027-01-01T09:41:10Z | `49081a5554bd75090a613d1c3f4f02c1c02b84bb` | 2027-01-01T09:43:29Z |
| E0-108 | `afa9307056b2023623a2d0d1df8e96bc577a637f` | 2027-01-01T09:43:37Z | `8a09ae93b5562d935205ca9b1681de944c3216e2` | 2027-01-01T09:44:06Z |
| E0-109 | `33be3b10e973f1cf84e1af38665494485bde5fa8` | 2027-01-01T09:44:20Z | `43e4c18f70605d4239bb3e77026ac26dc4c78b7b` | 2027-01-01T09:47:49Z |
| E0-110 | `5880ed714b3d1edd6fa38a0559f1d01b92670eef` | 2027-01-01T09:48:01Z | `f743ad66ff19c17113adba99048b95299d7a9317` | 2027-01-01T09:50:32Z |
| E0-111 | `3b7d7743b98c0a5273a2b748be15229c703a7509` | 2027-01-01T09:50:45Z | `308a8e7a6bcfbf6b8e3e48c1c6dc4e591c392db4` | 2027-01-01T09:56:19Z |
| E0-112 | `faec203553d3e31147672dc78231927afd024139` | 2027-01-01T09:56:31Z | `105f7439974381af1a19fbaa64fad5535c7b79a4` | 2027-01-01T09:59:31Z |
| E0-113 | `1de83eecdc86f3748f762aed429cc5e49bc8d148` | 2027-01-01T09:59:39Z | `63941ad607d6b570ddcd740aa6b12b4588f13e1b` | 2027-01-01T10:02:21Z |
| E0-114 | `43ec6048c2a0cb2f15741c20cc76d4ecd27f45fb` | 2027-01-01T10:02:28Z | `1ac4f9950d7bbc5d84c28e5aa67ac7f38d0c2353` | 2027-01-01T10:03:16Z |
| E0-115 | `c7ed61a1f55df91b47926a825d2376a9f74133dd` | 2027-01-01T10:03:24Z | `3b5427c6f11105bfc159828e9ab5e7c0ff8cb6d2` | 2027-01-01T10:03:35Z |
| E0-116 | `ef7deffd325ffd3d4b3ae719dd2ab1d6c1944907` | 2027-01-01T10:03:54Z | `67c6469a2f4ddf96b44ea98c71769e22e3933d05` | 2027-01-01T10:09:38Z |
| E0-117 | `82ffbd8afb2d11607c59ac802f6d95ec6fcc5991` | 2027-01-01T10:09:54Z | `85b9c6c0804972fcbae1f6b4d822e5a23799cad8` | 2027-01-01T10:16:05Z |
| E0-118 | `aa3530e583014c8f89cfe7b36a5fc80e17c05d09` | 2027-01-01T10:16:21Z | `0142664fe08de3e95de89e4906bb68062afb4bd9` | 2027-01-01T10:24:40Z |
| E0-119 | `a3e53e11c1619b02e440e03c85eb8dd5eea4a881` | 2027-01-01T10:24:48Z | `4ece975a83d60a47096686485a1b0fc264b3107c` | 2027-01-01T10:26:43Z |
| E0-120 | `4c259359d4bf5299fa0912292260a2da991d026b` | 2027-01-01T10:26:54Z | `1c2ccdf0179a43fad2b2b150e5f03d749d7729ce` | 2027-01-01T10:32:32Z |
| E0-121 | `8ffa642ae2103b09df86e131251a21f031a69a13` | 2027-01-01T10:32:40Z | `3e5300eb6a233d8510fd2495a0a9bf3ee92f94ad` | 2027-01-01T10:34:07Z |
| E0-122 | `19e383a583ed23e0a0fa5e1c3aaef169b5bbeb0e` | 2027-01-01T12:23:20Z | `eac1ce71e0e967cbbd83f169e772889d71202e3d` | 2027-01-01T12:33:05Z |
| E0-123 | `0d855b2b948661d3427dea6ec079a6373573184a` | 2027-01-01T12:57:08Z | `7c4d7c5afa40b4ab7471429d6ed80dd77cdbf35d` | 2027-01-01T13:11:14Z |
| E0-124 | `647684bc470a1d46a11440c212e8fb7710bfcf45` | 2027-01-01T13:11:32Z | `acc530c970584d04052fa1fa67bb137ce621d937` | 2027-01-01T13:28:40Z |
| E0-125 | `8592b847630fb6dcde6858012f607f7f952b3815` | 2027-01-01T13:29:12Z | `7dac25f1f00bd63aa072091a21d91e83096caa04` | 2027-01-01T13:54:45Z |
| E0-126 | `905be3d9af0e543e33d2329258f4205207dc1a26` | 2027-01-01T13:54:52Z | `2589402f6db08879ec0e1224285b9d0e318a6182` | 2027-01-01T13:55:52Z |
| E0-127 | `156d149348bd0f29ad937bff44492c47bf4faa9c` | 2027-01-01T13:56:00Z | `c451f706ad24be54f2e967f54e7553e545f34b01` | 2027-01-01T13:56:38Z |
| E0-128 | `23c7a8944ae6dd31f1778364dfad1a937c73bd7c` | 2027-01-01T14:56:11Z | `2a81e109caa583c950303d6c0dd28eb9ab09a2d4` | 2027-01-01T15:11:50Z |
| E0-129 | `26334ec03357d8c27c4db25204f382e4f81927c5` | 2027-01-01T15:12:14Z | `5ce6e4f808f5407b6c09b24fe1e7e690cd04e88a` | 2027-01-01T15:43:33Z |
| E0-130 | `c029ae6811598dcae9e9a605b963814ec430c4e1` | 2027-01-01T16:22:02Z | `da25df2c27e1e9928966d821a2b4cdcf9a9233be` | 2027-01-01T17:00:22Z |
| E0-131 | `a4b989c835916d70598384ec7c52dbad65574e7f` | 2027-01-01T17:00:29Z | `e9f23989fb9a7fefd42ad03945d0133111acbabf` | 2027-01-01T17:00:58Z |
| E0-132 | `f5e4d39a557d4b6895114483a4d0dd5633390c88` | 2027-01-01T17:01:05Z | `f0fce6cace92208eb55054d4e6722feedd14bc3d` | 2027-01-01T17:05:02Z |
| E0-133 | `4fb84b78ca556b0ce74dae448fd73b0a0d82d0da` | 2027-01-01T17:05:17Z | `cb1f15a12f9446732c55b9583500abeb8fc936fe` | 2027-01-01T17:45:57Z |
| E0-134 | `bc8d05e318f1699b1190f377f2963e995d83fb4d` | 2027-01-01T17:46:10Z | `79cb362c82817119cd0da1ce354b494c9a2d85dd` | 2027-01-01T18:09:32Z |
| E0-135 | `165c9636b0b7f7873b47d07a51f7f2b5088cca82` | 2027-01-01T18:09:39Z | `7e7148888127ca42d96dd82501582c3bfc93f305` | 2027-01-01T18:09:51Z |
| E0-136 | `d8e2484eba6d9862dcdcf0e146666935afece5ad` | 2027-01-01T18:09:58Z | `38b3da7e4969bf2b0b79a3f2d8c6db8e546e63ef` | 2027-01-01T18:14:48Z |
| E0-137 | `fe1a544a03b7850daaaec185d4370c1adaefb300` | 2027-01-01T18:15:28Z | `e6a6e3f8a01cd7499bbdc3f5171653652bcc7ab6` | 2027-01-01T19:24:45Z |
| E0-138 | `b114446f0622353876678028f6e92190e9f0b182` | 2027-01-01T19:24:53Z | `6d7ece2655c2edec0e07034d6582910f470060ca` | 2027-01-01T19:29:09Z |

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
