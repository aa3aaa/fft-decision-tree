# Eval mode

Status: **the ninth and tenth pieces of PR E of M4, the first two of eval mode**. Eval mode is the
only mode that times test lengths, and it starts only through the launcher (`docs/prereg.md` §2).
The ninth piece holds its rules for starting a slot, as functions of what GitHub and the Mac say.
The tenth reads that from GitHub (§4), and shows it:

```
fcp_launch --eval --status [--remote NAME]
```

It prints the four tags, the two builds, and for each slot its state, its attempts and whether it
may start. **It starts no slot yet:** `fcp_launch` and `fcp_slot` still run rehearsals only, on
train lengths. It exits with 0, or with 2 when something cannot be read or does not fit.

- Code, in the launcher's library: `bench/eval_rules.hpp` and `bench/eval_rules.cpp` (the rules),
  `bench/eval_world.hpp` and `bench/eval_world.cpp` (what is read).
- Tests, in `fcp_launch_tests`: `tests/eval_rules_test.cpp`, on made-up records, and
  `tests/eval_world_test.cpp`, on a bare repository in a temporary directory that stands in for
  GitHub. They run no slot, reach no network and time nothing.

## 1. When a slot may start

`start_refusal` gives the first rule that a slot breaks:

| Rule | Prereg |
| --- | --- |
| the tag `model-v1` is on GitHub, and `freeze-end` is not | §2 |
| E1 to E3: the tag `eval-v1` is on GitHub | §2 |
| T0 to T3: the tag `analysis-frozen` is on GitHub | §2 |
| every earlier slot has finished, in the order S1–S3, E0–E3, T0–T3 | §3, Slots |
| no later slot has an attempt | §3, Slots |
| the slot itself may have another attempt (§2 below) | §3, Attempts |
| S3, E3 and T3: the Mac has started on a later date than the last attempt of the two slots before ended | §2 |

`build_refusal` holds the binary to `builds.tsv`: its SHA-256 must be the one listed for the slot's
build, which is build 2 for S2, E2 and T2 and build 1 for the rest. The file has the columns
`binary`, `build`, `sha256`, `clang` and `sdk`, and exactly two rows, both `fcp_slot`.

`parse_tags` reads `git ls-remote --tags`, so a tag that exists only on the Mac does not count. An
annotated tag stands for its commit.

## 2. The state of a slot

| State | When |
| --- | --- |
| untouched | it has no attempt |
| open | it may have another attempt |
| blocked | an attempt is unresolved, or its end or push time is not known |
| session | an attempt is valid; for E0 and T0, every length has a valid part or its 3 attempts, and at least one part is valid |
| ended | it has no session and gets no further attempt: an attempt stopped other than under (d), a void one was pushed more than 24 hours after its end, or 3 are void; for E0 and T0, any part stopped or was pushed late, or no part is valid |

A slot has finished when it has its session or has ended. A late push leaves a valid attempt of an
S, E or T slot valid (§3, Attempts). It ends E0 and T0 even when the part is valid (§3, Slots).

## 3. Blind

`blind_refusal` says whether a slot's times may be read (§3, Blind). S1 to S3 open together, once
all three have finished, and so do E1 to E3 and T1 to T3. E0 and T0 each open on their own. A slot
finishes only when every attempt of it is settled, so each has ended and been pushed.

## 4. What is read from GitHub

Nothing is guessed: whatever cannot be read, or does not fit, stops the command with its reason.

- **The tags**, with `git ls-remote --tags`.
- **`builds.tsv`**, from `model-v1`'s commit, never from the checkout.
- **The records**: each slot has the branch `raw/<slot>`, which holds
  `results/raw/<slot>-<k>/` for each attempt. They are read as the launcher reads a rehearsal's
  ([launch.md](launch.md) §2). Each start record must be eval mode's, of the slot and attempt that
  its directory names, and a part's length must be one of its slot's. The attempts must be numbered
  1, 2, … over all slots, so a lost record is noticed.
- **Push times**, from GitHub's activity list for each branch, through its command line `gh`. An
  attempt was received with the first push that brought the last commit to change its files.
- **That no record was rewritten**: the same list must show one creation of each branch, and then
  only pushes. A forced push or a deletion stops the command.

An attempt ended when its end record says. Without an end record, it ended when `launch.tsv` says.
If the launcher was lost with the attempt, `launch.tsv` was written later by hand, so the time its
files were last written counts instead (`rule-d.tsv`).

The Mac gives two things: when it last started, and its local date.

## 5. Not yet

- The launcher running a slot in eval mode: the start record and its push to `raw/<slot>`, and
  `build_refusal` on the `fcp_slot` it is given.
- Every file the binary reads taken from the tagged commit, with its SHA-256 in the start record.
- The launcher and the preflight run from the `model-v1` tree, or from a fix on `post-freeze` (§2).
- E1 to E3's plan lists from `eval-v1`, and T1 to T3's from the first commit on `main` that holds
  T0's.
- The preflight's check of every plan against `accuracy-model-v1.tsv`.
- `fcp_slot` and `fcp_read` in eval mode.
- How a person settles an unresolved attempt. Today any later change to its files would also count
  as a late push.
- The exploratory test-A runs after `freeze-end`.

## 6. Readings for the author

Readings 1 to 6 were agreed by the author on 18 Dec 2026, as written here:
1. **No slot is skipped.** §3 times the slots "in this order", and also says that a slot that is not
   run is reported with the reason. The launcher has no way to skip one: a slot starts only when
   every earlier one has finished.
2. **An unresolved attempt blocks every slot**, until a person has settled it. Nothing is guessed.
3. **The push time is GitHub's**, not the Mac's. While it is not known, the slot is blocked.
   Exactly 24 hours is not late.
4. **"On a later date" is the Mac's local date** when the launcher runs.
5. **Finished includes ended without a session.** After S1's three void attempts, S2 still runs, as
   slots run "whatever the gate result".
6. **`builds.tsv` has two rows,** with the columns of §1, and its two SHA-256 must differ.

Not yet agreed:

7. **An attempt lost with its launcher ended when its files were last written**, by the Mac's clock.
   The 24 hours and S3's, E3's and T3's later date go by that time.
8. **A record branch that was forced or deleted stops eval mode.** Its records can no longer be
   trusted to be all of them, so a person has to look.
