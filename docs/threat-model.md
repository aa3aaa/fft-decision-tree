# Threat model

Status: **final (M3)**. The guarantee below is restated with its evidence, clause by clause, in
[guarantee.md](guarantee.md). What the checks leave open is in [known-gaps.md](known-gaps.md).

## What is trusted

- **The caller of the core**, and the memory it passes: the input, output and work buffers and
  the arena. The caller states their lengths, and the guarantee assumes those are true.
- **The core** (`core/`, `include/fcp/`): `fcp_load`, `fcp_execute` and the generated codelets.
  It is freestanding C17 with no heap, no globals, no recursion and no libm. The checks in
  `tools/` hold it to that.
- **The toolchain** that builds the core.

## What is not trusted

- **The plan blob and its length.** The attacker controls every byte. Realistic sources:
  - a plan cache file on disk that another user or process can write;
  - a plan received over IPC from a less trusted process;
  - a bug in the planner itself.
- **The planner** (`planner/`, C++20, about 17k lines). It is outside the trusted computing base
  by design. A planner bug may make a plan slow or numerically wrong, or get it rejected; it must
  never make the core unsafe. M3's planner bug injection tests that claim.

## The attacker's goal

To make `fcp_execute` read or write memory outside what the caller handed it, read memory before
it is written, run for longer than the blob's size implies, or make `fcp_load` itself misbehave
(out-of-bounds read of the blob, overflow, hang).

## The guarantee

This is from `docs/plan.md` §2. [guarantee.md](guarantee.md) restates it with its evidence, and
adds two parts from the attacker's goals above: the memory that `fcp_load` may touch, and
W(P) ≤ 2^34. It also names what the text below leaves out: the blob and the arena must not overlap,
and the arena must stay as it is between load and execute too.

> For every blob of length up to L_max, `fcp_load` terminates in O(len + n_ops²) steps (n_ops ≤ 4096; I1's interval merging is the quadratic part) and either
> rejects it with a specific status or produces a plan P.
>
> *Assume:*
> - the buffers have at least their declared lengths;
> - in, out, work and the arena are pairwise disjoint, except that in == out exactly when
>   IN_PLACE is set;
> - neither the arena nor the buffers are modified during load or execute.
>
> *Then* `fcp_execute(P)`:
> - reads only IN, the tables, and elements of OUT and the work area that it has already written;
> - writes only OUT and the work area (the SCRATCH buffers, and the staging area past them that `fcp_plan_work_elems` counts);
> - performs exactly W(P) element-steps;
> - writes every element of OUT.

W(P) is the sum of `docs/format.md` §5: each invocation of an op counts max(DST, SRC) elements,
except a GENERIC DFT invocation, which counts r², its direct sum.

## Design consequences

Each of these comes from the attacker model above.

- **One copy, then parse.** `fcp_load` copies the blob into the arena once and reads only the
  copy. A blob that changes underneath it (shared memory, a file being rewritten) cannot pass one
  check and fail another.
- **No size read before the copy.** The arena size is a function of the blob's length alone
  (`fcp_arena_size`), so nothing is read from the blob to size the arena, and there is no
  time-of-check-to-time-of-use gap between a size query and the load. A too-small arena is its
  own status.
- **Checked twice.** `core_tests/test_load.c` runs the loader and the executor against
  `tools/fmt_model.py`, an executable reading of `docs/format.md`, on thousands of blobs, in the
  plain, ASan/UBSan, MSan and `-fbounds-safety` builds; `fuzz/load.c` fuzzes both, with guard pages
  around every array and a monitor for reads of unwritten memory, and `tools/fuzz_control.py` shows
  that it finds the hole when one of twelve rules is switched off. `core_tests/access_monitor.c`
  checks every load and store of the core at -O0 against the plan: the blob is read once, and each
  op touches only what it names. `docs/mutation-sweep.tsv` shows, for each condition in the
  loader and the executor, the test that fails when it is broken, or why none can. And
  `docs/rule-witnesses.tsv` shows, for each of the loader's tests, the golden blobs that would break
  the guarantee if that test were gone.
- **Judged by harm, not by rule.** `core_tests/field_sweep.c` asks of each plan that loads whether it
  can do harm. It lists every element that each op touches, from the blob alone, and shares no
  method with the loader: no hulls, no intervals, no sorted strides. It takes small plans of every
  kind of op and slot, and one op of each shape in the golden blobs, and gives every field, and
  every two fields at once, their boundary values: 210 million blobs, of which 1.48 million load.
  None does harm. `ctest -R field_sweep` runs all of it in the plain builds, and a sixteenth in the
  ASan/UBSan and `-fbounds-safety` builds. `tools/field_sweep_control.py` weakens a rule in nine
  ways that the C driver and the access monitor do not notice, and the sweep must find each. Its
  limits: it lists plans of at most 2 048 elements and 8 192 element-steps, changes one op at a
  time, and does not try three wrong fields at once.
- **An opaque plan type.** `fcp_plan` is an incomplete type, so a caller cannot cast arbitrary
  memory into a "verified" plan.
- **A loaded plan is only read.** `fcp_execute` writes to neither the plan nor its arena, and the
  core has no state of its own, so several threads may run one plan at once, each with its own
  output and work arrays (`core_tests/thread_test.c`).
- **No control flow in plans.** Ops run in order, with no loops, calls or branches, so
  termination and the work bound W(P) follow from the op list.
- **Dispatch by `switch`.** Plan bytes select a case, never a function pointer, so plan memory
  cannot redirect control flow.
- **Overflow-checked u64 arithmetic** for every address, and `uintptr_t` for range comparisons
  between distinct objects, because comparing unrelated pointers is undefined in C17 (6.5.8p5).
- **Canonical encoding.** A field the core ignores is a field an attacker can use to smuggle
  state or hide a second meaning, so there are none (`docs/format.md` §2).

## Out of scope

- The numerical correctness of a hostile plan: it can compute the wrong transform.
- Timing side channels: run time depends on the plan and on the data's location.
- Spectre-class speculative attacks.
- An attacker in the same address space, who could change the buffers or the arena during a
  call; that breaks the third assumption.
- Denial of service beyond W(P) ≤ 2^34 element-steps, the generic DFT's r² per invocation
  included: a valid plan can still be slow.
