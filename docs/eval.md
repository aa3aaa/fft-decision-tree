# Eval mode

Status: **the ninth piece of PR E of M4, the first of eval mode**. Eval mode is the only mode that
times test lengths, and it starts only through the launcher (`docs/prereg.md` §2). This piece holds
its rules for starting a slot, as functions of what GitHub and the Mac say. **Nothing calls them
yet:** `fcp_launch` and `fcp_slot` still run rehearsals only, on train lengths.

- Code: `bench/eval_rules.hpp` and `bench/eval_rules.cpp`, in the launcher's library.
- Tests: `tests/eval_rules_test.cpp` (in `fcp_launch_tests`), on made-up records. They run no slot,
  read no git and time nothing.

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

## 4. Not yet

- The launcher in eval mode: the hooks that read the tags, `builds.tsv` and the records from
  GitHub; the branches `raw/<slot>` and the directories `results/raw/<slot>-<k>/`; attempt numbers
  over all slots.
- Every file the binary reads taken from the tagged commit, with its SHA-256 in the start record.
- E1 to E3's plan lists from `eval-v1`, and T1 to T3's from the first commit on `main` that holds
  T0's.
- The preflight's check of every plan against `accuracy-model-v1.tsv`.
- `fcp_slot` and `fcp_read` in eval mode.
- The exploratory test-A runs after `freeze-end`.

## 5. Readings for the author

Not yet agreed:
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
