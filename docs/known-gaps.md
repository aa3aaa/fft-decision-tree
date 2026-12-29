# Known gaps

The checks in `tools/`, `core/core_config.h` and the CMake guards are meant to catch mistakes in
this repository's own code: an accidental libm call, a stray global, a sanitizer flag lost in a
refactor, a document committed by accident. They are not meant to stop a contributor who sets out
to get past them. Three adversarial review rounds of M0 produced the list below. Each item can
only be reached by writing something deliberately unusual, or it is a limit accepted for now.
Items move out of this file when a later milestone fixes them.

## Core source rules (`tools/check_core_rules.sh`)

- The rules run on the source text, and then on clang's preprocessed text, where a name that `##`
  pasted together is whole. The second pass sees one configuration, that of the core's own flags on
  the machine that runs it: a name pasted together in a branch of `#if` that this machine does not
  take is missed. The core has no such branch today. The rules on headers and `#include` are lexical
  only.
- The poison list in `core_config.h` is best-effort (common libm, allocation, stdio and process
  names). The guarantee that the built core calls nothing else is `tools/check_freestanding.sh`.

## Floating point outside the CMake build

- In the CMake build, the core flags come after every other flag on the command line, and
  configure refuses per-source flags, so no fast-math sub-flag can reach a core file.
- A build outside CMake that passes `-fno-honor-nans`, `-fno-honor-infinities`,
  `-fno-signed-zeros`, `-fapprox-func` or `-ffp-contract=fast` after the core flags is not
  detected. No macro reveals these flags, and the one pragma that undoes them,
  `float_control(precise, on)`, also turns `__builtin_sqrt` and `__builtin_fma` into libm calls,
  so `core_config.h` does not use it.
- A universal macOS build with an x86_64 slice stops at the x86-64 `-mfma` `#error`. That is
  deliberate, and such builds are unsupported.

## Archive checks

- `check_freestanding.sh` counts native members against `objdump`'s "file format" headers. A
  native member named like the archive symbol table (`__.SYMDEF*`), or a section whose name
  contains "file format", can upset the count. Both need custom names, and section attributes
  and assembly are poisoned in the core.
- Mach-O `__DATA,__const` is allowed: it holds `const` data that needs relocation. Writing to it
  would mean casting away `const`, which is not detected.
- `check_instrumented.sh` requires the 8-bit-counter coverage hook of each member of a fuzz build,
  and `run_fuzzers.sh` a hook on at least one comparison of the core (`trace-cmp`). It does not
  check that each member's comparisons have one. Dropping `indirect-calls` goes unnoticed; the core
  calls nothing through a pointer.
- The bounds canary accepts any `SIGTRAP` (exit 133) as the `-fbounds-safety` trap.

## UBSan null controls

- `core/san_probe.c` probes one check from each UBSan group the core relies on: signed overflow
  for the default `undefined` group, unsigned overflow, implicit integer truncation, and unsigned
  shift base. A target-level `-fno-sanitize=<one check>` that removes some other single check of
  the default group (alignment, shift exponent and so on) is not detected. Per-source flags are
  refused, so this needs an edit to the core target's own options.

## Provenance (`tools/check_provenance.sh`)

It is a best-effort net. The go-public gate in `docs/plan.md` §10 is a human review.

- `git revert`, `git cherry-pick` and `git rebase` run no pre-commit hook. The pre-push hook checks
  what they made before it is published, where the hooks are installed and `--no-verify` is not
  given. Behind it, CI's `--history` sees such a commit only once it is public.
- Contents are read as bytes, with NULs removed (so ASCII, UTF-8, UTF-16 and UTF-32 text are read).
  Compressed data without a signature at offset 0, base64 and other encodings are not decoded.
- The patterns cover the one course-code shape (`COMP`, up to three separators, four digits) and
  the one student-ID shape (`z` and seven digits). Other course prefixes or spelled-out codes are
  not caught.
- The two- and three-byte signatures (gzip, JPEG) can flag a legitimate fuzz seed or golden
  file by chance. This fails closed: rename or regenerate the file.
- CI fetches every ref from the remote, so a ref that exists only in a local clone is not seen,
  but it is not pushed either.

## Self-tests

- The "core flags" self-tests read their flags from `core/CMakeLists.txt`, but they run the compiler
  themselves. The CMake-built core is covered by the build itself, the canaries and the
  configure-time guards.
- `tools/mutation_sweep.py` has self-tests for how it finds and breaks the conditions of a function,
  what it takes for a failing test, and its verdict on the table, not for its build nor for the
  mutants that are listed by hand. Each run first requires the core without a mutant to pass, and
  then every mutant listed as killed to be noticed again.
- `tools/rule_witness.py` has self-tests for how it finds the tests and reads the monitor's output, not
  for its build. Each run first requires every golden blob to get its own status without a mutant. The
  monitor's `--one` mode has one ctest, on a blob that is rejected: a correct core gives it no
  violation to print.
- `tools/planner_bugs.py` has self-tests for how it puts an edit behind its switch, how it reads the
  core's outcome, and the switch of the monitor's mutants, not for its build or its runs. Each run
  first requires every request to plan and run right, and clean under the monitor, without a bug.
- `tools/cbmc_load.py` has self-tests with a stub in CBMC's place, as the lint job has no CBMC:
  which of CBMC's answers it refuses, not what CBMC proves. Each run carries its controls: a blob
  that loads, the cut reached where it must be, a write past the arena, and three mutants that CBMC
  must catch.

## CI on macOS

- The macOS checks run on `main` and on demand only, and no branch waits for them. A fault that only
  they would find is seen after the merge, by looking at `main`'s run.
- From 9 to 22 Dec 2026 they did not finish. They were one job, and it reached its limit of 30
  minutes on each push to `main`, or found no machine. The Debug tests ran, but the tests under ASan
  and UBSan were cut short and the `-fbounds-safety` build never began. They are three jobs now. The
  core itself had its last full pass on 7 Dec: `core/`, `include/`, `core_tests/` and `fuzz/` did
  not change in between. The sanitizers on Linux ran on every push.

## Plan format v1 (M1)

Limits accepted for v1, from the four lowerings (`docs/lowerings/`) and the format review:

- **No base offset for INDEXED slots.** An INDEXED DST writes all of [0, len) of its target and an
  INDEXED read claims [0, bound), so a gather or scatter cannot target a sub-range of a buffer.
  Unpadded Rader nesting then costs up to two SCRATCH buffers per level, and 14 SCRATCH buffers
  always allow six levels: p = 2879 has exactly six. Seven levels fit only when the innermost one
  is fused with two passes (`docs/lowerings/rader.md` §4). The smallest p with seven levels,
  34 549 (p − 1 = 12·2879), does not fit, fused or not, so it needs form (b) or padded children.
  Rader form (a) also cannot lower p when p − 1 has two prime factors above 64; the smallest such
  p is 11927 (p − 1 = 2·67·89), where the model raises `ValueError` and the C++ planner throws
  `unlowerable`. Both are limits of `rader()` and the model alone: `lower()` has a plan for both p,
  for 34 549 from the tree `rader_tree()` gives and for 11927 from one that it does not write
  (Good-Thomas inside), with at most four SCRATCH buffers (`docs/lowerings/composition.md` §3).
- **Whole-tree caps.** A nested tree can pass the 4096 ops or the 64 tables with every node in
  range, and since tables are shared, the sum over its nodes does not say so. `lowerable()` is asked
  about the whole tree (`docs/lowerings/composition.md` §7).
- **No twiddles on a generic DFT.** A generic pass after the first applies its twiddles with a
  separate in-place CMUL: one more op and N element-steps (Rader p = 859: 2 of 12 ops).
- **No per-op direction.** Lowerings that need the other direction fold the index reversal into
  an INDEX_U32 table. v1 has no REVERSE flag. The gather it would save was not timed.
- **Coverage.** A convolution lowering (Bluestein, padded Rader) needs M ≥ 2n − 1 elements per
  buffer and usually two buffers, so work_elems ≤ 2^28 alone would allow n ≤ 2^26. For Bluestein
  the blob's 2^31 bytes bind first: every n ≤ 2^24 fits at every M offered, and no n above
  23 059 204 fits at any (`docs/lowerings/bluestein.md` §8, G4). The matching limit for padded
  Rader has not been worked out. H3's n ≤ 2^28 is wider than the set of n known to be plannable.
- **What the golden blobs do not cover** (`core_tests/golden/`). The positive blobs are 92 plans that
  the planner writes today and 13 built by hand, not every legal combination. None of them has, for
  example:
  - a COPY or a ZERO with an INDEXED DST, an ADDB with an INDEXED SRC, or a CMUL from an affine SRC to
    an INDEXED DST;
  - an ADDB in place, or a CMUL or a twiddled codelet in place on an INDEXED slot;
  - a twiddled codelet with both slots INDEXED, or TW_OUT to an INDEXED DST;
  - an INDEXED DST in an op without a loop;
  - DST and SRC apart in one buffer, except in a COPY and in one DFT;
  - three or four loops on an op other than a DFT or a CMUL;
  - a radix other than 2, 3, 4, 5, 10, 11, 12, 21 and 64 in a GENERIC DFT.

  Each negative blob changes one field of a positive one, or a few, or cuts its end off. None ends
  inside its op records, none has opcode 5 with a radix above 1, none goes past the cap of 2^31 on the
  blob, and only some of the reserved and unused fields are set. Where a blob breaks two rules, the
  order of the two is pinned only if one of the negative blobs happens to break both; W1 before F1 is
  not. These are the cells found so far, and the list is not complete. A later change that only touches
  such a cell can pass the goldens.
- **Who wrote the golden expectations.** The outputs of the positive blobs are tied to the
  double-double reference (`ref/`). The statuses of the negative blobs are confirmed only by the core
  and by `tools/fmt_model.py`, and the same author wrote both from `docs/format.md`.

## Loader and executor monitors (M1)

- `fuzz/load.c` runs each loaded plan twice with two different NaN fills of the memory no op has
  written, and requires bit-identical outputs. A read of unwritten memory is missed when its NaN
  is masked by a NaN from a table (a table value the fuzzer chose), since NaN payload
  propagation keeps one operand's payload.
- W(P) charges max(DST, SRC) elements per invocation, or r² multiply-adds for a GENERIC DFT. It
  does not charge the r-element gather and scatter of a staged invocation (GENERIC or INDEXED) on
  their own. `core_tests/access_monitor.c` counts them, as loads and stores.
- The differential test (`core_tests/test_load.c`) compares the C loader with
  `tools/fmt_model.py`, which was written from the same document by the same author. A misreading
  that both share is not caught by it; the adversarial reviews of `docs/format.md` are the check
  on that. A later change of meaning made in both is seen by the golden blobs where they cover it;
  a misreading that was there when they were written is in them too, unless it makes an output
  wrong.

## The bounds proofs (M3)

`proofs/z3/` and the small-width tests (`core_tests/test_corner.c`) are about O3's bound, D1 and W(P).
What they do not show:

- **The formulas are written by hand.** The limits in them are compared with the core's headers. That
  the C code computes the formula is tested, not proven: at 8 bits on every input of one term, at 12
  bits too (in the job `linux-exit`, on demand; a routine run takes ten of the 4096 offsets), and at 2
  bits on every input of all five terms. The width the core uses is 64 bits.
- **The executor forms its addresses with its own code**: `exec_addr` in `core/exec.c`, and for a DFT of
  a fixed radix the generated codelets (`core/codelets/codelets.c`) for the innermost loop. That they
  evaluate the address the lemma is about is tested, not proven: by the outputs the golden blobs and
  the corpus expect, by `tests/codelet_test.cpp` (which elements a codelet touches), and by the
  sanitizer builds and the fuzzer.
- **That a tiling covers its range is tested, not proven**: on every op of the shapes listed at
  `load_geometry_matches_the_addresses` (`core_tests/test_load.c`), up to four loops.

## The mutation sweep and the access monitor (M3)

`docs/mutation-sweep.tsv` lists every condition of `core/load.c`, of `core/corner.h`, which it
includes, and of `core/exec.c`, broken one at a time, and what notices it.
`core_tests/access_monitor.c` checks every load and store of the core on the golden blobs and the
corpus. What they leave open:

- **Nine of the sweep's mutants change something that no test sees**; their reasons start with "not
  seen". Seven make an in-place DFT take the out-of-place codelet, whose `restrict` no longer holds then:
  undefined behaviour that today's compilers do not act on. Two change a length that only an
  `-fbounds-safety` build reads, and the sweep does not run that build.
- **The reasons of the other 77 mutants that pass are arguments, not proofs.** Each says why the mutant
  changes nothing that a caller can see. Every sweep also runs all 86 on the corpus, and the monitor was
  run on them once by hand, on the golden blobs. Neither reports any.
- **Four mutants pass or fail with the compiler.** They compute `NULL + 0`, which C17 leaves undefined and
  C2y defines. The UBSan of clang 18 (CI on Linux) reports it and that of a newer clang does not. The core
  itself never computes it.
- **One change at a time.** Two tests that each cover for the other would both look redundant; a pair
  of them broken together is not in the sweep.
- **The generated codelets are not in the sweep.** They have no conditions but their loops. Their
  generator's self-test, `tests/codelet_test.cpp` and the monitor cover them.
- **The monitor sees the core at -O0.** An optimiser merges, drops and reorders accesses, and what an
  optimised build does in their place is the compiler's business.
- **The monitor sees the plans it is given**, up to W(P) = 2^20 and 2^20 elements of SCRATCH, not every
  plan. After a long fuzz run it reads the corpus that the fuzzer kept (`tools/fuzz_campaign.py`), not
  every input that was tried.
- **The bound on the loader's work is measured, not proven**: at most 32 accesses for each byte of the
  blob, and the looks at intervals that `docs/format.md` §6 states, on those blobs and on one plan of 1024
  ops that is built to need the most. The 32 is not a limit for every plan: `load_sets_add` writes
  back each interval that it keeps, at every call, so a plan of more ops can need more.

## Fuzzing (M3)

`fuzz/load.c` loads every input and runs each plan that loads twice, against guard pages and with a
different fill each time. `tools/fuzz_control.py` switches off one rule at a time and checks that the
target finds a blob that shows it. What they leave open:

- **Four tests of the loader are not seen by the target** (`NOT_SEEN` in `tools/fuzz_control.py`). With
  each one switched off, 2 million inputs gave no crash: S2, A1, A2, and D3 for the source of an op. A
  blob that breaks one of them makes an op read or write memory that the plan owns, in the same order
  in both runs, so neither a guard page, a sanitizer nor the fills notice it. The golden blobs and the
  C tests check those rules, and the mutation sweep shows that a test notices each of them. The access
  monitor reports A1's golden blobs with A1's test switched off. With S2's, A2's or D3's switched off,
  their golden blobs run clean or are rejected by I1 or F1 (`docs/rule-witnesses.tsv`).
- **Two more are found, but too slowly to be part of the check** (`SLOW`): O4 after about a million
  inputs, and D1's last test after about 80 000, on the author's Mac.
- **The control counts inputs, not seconds.** docs/plan.md §5 asks that the fuzzer find a removed
  bounds check within a fixed time. Each of the twelve rules must instead be found by a run of at most
  400 000 inputs from the seed corpus, with one of the random seeds 1 to 5, tried in turn: a budget that
  does not depend on how fast or how busy the machine is.
- **A run of the control is not repeatable.** libFuzzer does not run the same on two machines, or
  always twice on one, with the same seed. With seed 1, one Linux runner found O2's test of an op's
  table after 18 029 inputs, and another, in the first long run of `fuzz.yml`, not in 400 000. With
  seeds 1 to 10 on the author's Mac, the other eleven rules were found every time within 55 000
  inputs, and that one took from 8 564 to 320 491 inputs, with one miss. An exponential fit gives a
  miss of about one in eight for each seed; if seeds miss independently, the control fails for this
  reason about once in 30 000 runs. A failure is still one to read: a rule that no seed finds may be a
  real change.
- **The target's limits are not the format's**: 2^14 elements in n and in the work area, 64 ops and
  2^20 element-steps in a plan that is run, and inputs of at most 16 KiB. A bigger plan is loaded and
  not run. The plans at the format's own limits are golden blobs.
- **W1 is never broken by the fuzzer.** A plan of more than 2^34 element-steps is far above the
  target's limits; the golden blobs have one.
- **A status count says that the fuzzer found a blob that breaks a rule**, not that it found every way
  to break it. The seeds are all valid plans, so each rejection in the counts is one that the fuzzer
  made itself.

## The rule witnesses (M3)

`tools/rule_witness.py` switches off each test of the loader that returns a rule's status, and runs that
rule's golden blobs through the access monitor (`docs/rule-witnesses.tsv`, `docs/guarantee.md`). What it
does not show:

- **It tries the golden blobs only**, 1 to 47 of them per rule. A rule with no witness may still be
  the only thing that stops some other plan; twelve rules have none.
- **One test at a time.** Two tests that stop the same blob both look unneeded for it.
- **What a violation breaks is read from the monitor's message**, by the patterns in the tool's
  `BREAKS`. A new kind of message counts as breaking the format only until a pattern names it.
- **The monitor prints each kind of violation once**, and two messages are of one kind when they
  differ only in their numbers. Past 32 kinds it prints every message. A run is judged by its worst
  kind.
- **The monitor's limits apply**: it sees the core at -O0, and a blob above 2^20 element-steps is only
  loaded. Five blobs are too big to run with their test switched off.
- **A test is one condition the tool can parse**: an `if` that returns the status, each operand of a
  top-level `||` in it, or a `? FCP_OK :` return. The tool stops on any other return of a rule's
  status. A test written some other way is not tried.

## The planner bug injection (M3)

`tools/planner_bugs.py` puts bugs into the planner's lowerings one at a time and asks the core what it
makes of the plans (`docs/planner-bugs.tsv`, `docs/guarantee.md`). What it does not show:

- **The bugs are chosen by hand**: 20, one edit each, plus three where the planner's own checks might
  catch them. A bug of another kind, or two at once, is not tried.
- **The requests are a fixed list of 24.** A bug that only a request outside the list reaches is not
  seen. No node of a request may have a pre-registered test or stress length, which leaves out radix
  8 among others.
- **A wrong answer is judged on the four pre-registered accuracy inputs of its length** against the
  bound 8*u*L. A bug whose plan is wrong on other inputs only would look harmless.
- **The monitor's limits apply**: it sees the core at -O0, and a blob above 2^20 element-steps is only
  loaded. No blob of the list is that big.
- **What a violation breaks is read as `tools/rule_witness.py` reads it** (its `BREAKS`), with the
  same limits.

## CBMC's proof of `fcp_load` (after M3)

`tools/cbmc_load.py` runs CBMC on `proofs/cbmc/load_harness.c` once for each blob length up to 224
bytes. The next section's proof covers the accesses of `fcp_load` at every length, but in parts that
are fitted together by hand. This one is of the loader in one piece, with the plan, the copy and the
ops in one arena, so at these lengths it needs none of that fitting. It also proves that every loop
ends, which the other does not. What it does not show:

- **Blobs of at most 224 bytes.** That is a header, IN and OUT, and one op: the smallest plan that
  loads. No table fits, so the proof never runs T1 to T4 on a table, O2's checks of a slot that
  names a table always refuse, and no rule sees two ops. Every longer blob rests on the proof in
  parts, the tests, the sanitizer builds, the fuzzer and the access monitor. A run at 224 bytes
  takes about 3 minutes and 3.2 GB on the Mac, and lengths with more ops or tables would take more.
- **Below 224 bytes, the proof runs on a copy of the loader** in which the calls after
  `load_header` are an assertion that they are not reached. CBMC proves the assertion, so the copy
  does what the loader does at those lengths. The cut control shows that the assertion fails where
  a blob can pass the header.
- **`fcp_load` only.** What a loaded plan does when it runs is the next section's proof. A NULL
  pointer and a misaligned arena are not in this one: the harness gives neither, and `fcp_load`
  returns before it touches memory for each.
- **The arena's size is at most `fcp_arena_size`.** A larger arena is not in the proof. `fcp_load`
  only compares `arena_size` with the size it needs and stores it in the plan.
- **CBMC reads the source, not the binary.** It checks the preprocessed C with its own semantics. What
  clang makes of it at `-O2` is tested by the sanitizer builds and the fuzzer.
- **CBMC checks objects, not the parts of the arena.** The arena is one object, so an access that
  leaves the blob's copy but stays in the arena, a read of the ops past the copy's end say, is in
  bounds to CBMC. The access monitor, on the golden blobs and the corpus, checks that the loader
  reads each byte of the blob once.
- **The harness types the arena** as `load_layout_for` lays it out (`struct cbmc_arena`), so that
  CBMC can track the plan's fields; in an untyped arena the proof does not fit in memory. The type
  does not change which accesses are in bounds, and the harness asserts that its size is
  `fcp_arena_size`.
- **The loop bounds are the tool's.** `LOOPS` gives each loop the most iterations a blob of that
  length allows, and CBMC's unwinding assertions prove that each bound is enough. A loop `LOOPS`
  does not know stops the tool.
- **The three mutants are chosen by hand**: a read past the blob, an arena too short accepted, and
  an index past the table array. Each shows that a kind of property can fail, not that every bug
  of its kind would. None of them writes past the arena: two mutants that did (the ops decoded into
  the interval pool, the blob copied there) each used more than 3 GB without a verdict, one after
  39 minutes. The arena control, a write one byte past `fcp_arena_size` in the harness, shows
  instead that CBMC reports such a write, but not how soon it would find one deep in the loader.

## CBMC's proof in parts, of `fcp_load` and `fcp_execute` (29 Dec 2026)

`tools/cbmc_exec.py` proves in parts that every access of `fcp_load` is in the blob, the arena, its
own variables or `*plan`, for a blob of any length, and that every element `fcp_execute` touches is
in its array, at every size the format allows ([guarantee.md](guarantee.md) has the claims and the
parts). What it does not show:

- **The parts are fitted together by hand.** What one part takes for granted, another must prove.
  Three reviews in a row found facts that nothing proved. So `proofs/cbmc/assumptions.txt` now has a
  row for each assumption, stand-in and separate object, 118 in all, with the assertions that prove
  it. The tool checks that each assumption and stand-in has its row, and that the assertions named
  hold in the proof. It cannot check that an assertion says as much as the fact beside it, that
  every separate object has a row, or that a harness runs every state that its row names. Those were
  read. A fourth review found states that no part ran: a call in place, NULL work arrays, and two
  slots with one array. The same search in the loader's parts found that READ and DECODE never
  started after a read that was out of range, and that nothing asserted that a slot whose corner is
  asked for has an element. They are in now, but nothing shows that there are no others. Not every
  assertion named has a mutant that breaks just that one: the tool prints how many do. Of each it
  shows that it is reached, so none holds for want of a case.
- **One step is read, not proven**: that nothing in the core depends on where an object lies, but for
  seven tests. `fcp_load` tests that the arena is aligned. `fcp_execute` tests that the plan is where
  it was loaded, that the call's arrays are aligned, and whether IN and OUT are the same (one test for
  each half). `exec_overlap` compares the ends of two arrays, twice. LOAD and TOP run these. A fault
  that compared other addresses, an op's with the first op's say, could pass every part, because the
  harness has the op, the plan and the arena apart.
- **Parts of the arena are objects of their own.** The arena as one array of bytes, with the plan
  and the ops in it, does not fit in memory. So the plan is an object apart from the arena, and so
  are the record and the word of `raw_ok` that DECODE writes, the op that OPS reads, and the
  intervals in SETS. An access past one of them leaves its object, which CBMC reports, and a
  stand-in checks where in the arena it lies. That a write to one is not seen in the others rests on
  PLAN's proof that the parts are apart, and is fitted by hand like the rest. That a function leaves
  a byte alone is asserted when it ends. A write to another part of the arena that it takes back
  itself would not be seen. In the core only T4 takes writes back, in the blob's copy, and there the
  loops' invariants say what they leave.
- **Of the loader, only its accesses and what the executor needs of an accepted plan.** Not that its
  loops end, that the status is the right one, or that every rule is checked as the format says. The
  tests, the monitor and the fuzzer are the evidence there, and `tools/cbmc_load.py` proves up to
  224 bytes that the loops end.
- **A line that runs is not every case of it.** The tool checks that each line of the loader runs in
  some part, but for two that never do. An assumption that hides a whole line is seen. One that only
  leaves out some values on a line is not, unless a mutant or a reader finds it. One such thing was
  found by reading: that no byte of the arena changes was asserted of accepted plans only. A write
  into the plan's own bytes before a refusal would not have been seen.
- **One op, or one table, stands for each.** OPS takes any op of the plan, chosen before `load_ops`
  runs. The loops over the ops have invariants that CBMC proves, from the first op to the last, and
  O1 to W1 pass over every op but the one, so the accesses that they make for an op are seen in the
  run where it is the one. The choice changes nothing that the loader does, so what
  holds of the one holds of each. That argument is the harness's, not CBMC's. It needs that an
  iteration returns an error or goes on to the next op, and never ends the loop early or passes over
  an op. CBMC proves that in the iteration of the one; an earlier version did not, and a second
  review found it. TABLES does the same for the tables that T4 marks. It does not show that T4 looks
  at every table, and nothing here needs T4's result.
- **Initialisation, aliasing and the rest of the guarantee.** CBMC gives any value to an element
  that nothing wrote, and does not report the read, so G1's "already written" is not in the proof.
  Nor are `restrict`, the order of reads and writes that A1 is about, termination, G3 or G4.
- **SPANS cuts the work arrays at 2^33 elements**, for the memory that CBMC can address. A call may
  give longer ones. An access past the cut would be reported, and a plan uses at most 2^28 + 128.
- **In RUN and the codelets a loop is one iteration, of any number.** Before it, the harness gives
  any value to all that an earlier iteration may have written. For the functions that run an op,
  FRAME proves what that is. For the codelets the tool reads it from the text: each statement of
  their loops sets a new `const double` or an element of DST, from elements and constants, with no
  call but `__builtin_fma`, or the tool stops. All other loops are
  unrolled in full or have an invariant, and CBMC proves both. An earlier version used
  `goto-instrument --havoc-loops`, which skips what is written through a pointer in a struct. A
  review found that, and the mutant "an index depends on what a loop wrote" now looks for it.
- **The source is edited, in a temporary copy.** The products in `exec_addr` and `exec_generic`, the
  indices of the codelets, the address of T4's marks, the reads of the ops in `load_ops`, the record
  and the word that `load_decode_ops` writes and the plan that `fcp_load` lays over the arena are
  written as calls, so that the harness can say what is known of them. So is each array at the place
  where the functions that run an op use an element of it. The checks of `load_ops` pass over the
  other ops, and the loops above become one iteration. The tool counts these edits and checks that
  undoing them gives back the file. One edit is not undone: for each codelet, the bodies of the
  other 83 are taken out. The tool checks instead that the file has the 84 by name, and proves each.
- **One check is not on for the codelets**: that computing a pointer does not leave the object. Each
  access there is an array and one index, which INDEX proves below a 32-bit length.
- **Two parts rest on z3's integers.** PRODUCT and CORNER go to z3 with its translation of
  bit-vectors to integers with bounds, which is newer than its other solvers. The controls of those
  parts fail as they should, but nothing else checks its answers.
- **CBMC reads the source, not the binary**, as above.
- **The mutants are chosen by hand**: 127 of the loader and the executor and 8 of the codelets. Each
  shows that a kind of property can fail, not that every bug of its kind would be found. An
  edit that does not fit the file, or a loop that the tool does not know, stops it. The tool has no
  self-tests, but two of the mutants show that its checks of the text stop it, and its check of the
  table of the assumptions must see five planted faults on each run.

## The M1 review (27 Nov 2026)

An adversarial review of M1 kept 58 findings. The ones that could happen by accident are fixed
(`m1/review-fixes`, `m1/footprints`). These stay open, narrowed to what the code does:

- **Footprint monitor scope.** `Codelets.EachTouchesExactlyItsFootprint` sees an undeclared
  read only when its value reaches an output, and an access past the arrays only in the
  sanitizer builds, where the arrays end exactly at the declared span.
- **Radix 16 with output twiddles is scalar.** Its vectorised loop needs a stack frame over the
  core's 1024-byte limit; `tools/check_vectorised.sh` exempts that pair. The planner's DIT plans
  use input twiddles; DIF plans with radix 16 run the scalar loop.
- **Blob cap.** Stockham plans pass `FCP_MAX_BLOB_BYTES` (2^31) from n = 77 760 000 (DIT) and
  110 716 875 (DIF), so `fcp_load` rejects them with `FCP_E_BLOB_SIZE`. `stockham()` still builds
  them, allocating several GB first, instead of refusing. `lower()` refuses them before any table.
- **Fuzz monitors.** In `fuzz/load.c`, OOB reads of tables land in the arena's loader-owned memory,
  which ASan does not poison; the two-fill monitor sees only unwritten reads whose values reach OUT;
  and F1 ("writes every element of OUT") is not monitored for in-place plans. The access monitor
  (M3, above) checks all three on the golden blobs, the corpus and what the fuzzer keeps.
- **Harness vs. the prereg's procedure.** Fixed in M4, for the harness that `model-v1` will freeze
  and for `fcp_aa`: blobs are read from a file before each batch (`plan_file_factory`), the m probe
  is in the ledger (rows with round `probe`), and the fuzz launchers take the bench lock
  (`tools/bench_lock.py`). `fcp_context` and the clock diagnostics, whose runs are over, still keep
  their blobs in memory and leave their probes out of the ledger. The lock is advisory: a fuzz
  target started by hand, outside the three launchers, does not take it, and the preflight's process
  check is what sees it.

The full list, with the status of each finding, is kept with the review's output outside the
repository.

## The exit sweep (M2)

`tests/exit_test.cpp` holds every N from 2 to 4096 and the stress lengths to 8·u·L. What that does
not show:

- **Above N = 64 it runs a fixed list of plans per family, not every tree**
  (`tests/exit_plans.hpp`). A 7-smooth N takes at most three radix orders, and any other composite N
  one pass list, DIT and DIF. Good-Thomas takes the first coprime split, the direct and rotated
  forms of the first split with both factors ≤ 64, and, from three prime powers up, all of them in
  one node. Rader takes form (a) with nested blocks of either form, and form (b) at the smallest M
  and at the power of two; Bluestein takes the same two. The composer's other nestings have their
  own tests, on a sample of them from N = 65 to 512 (`tests/compose_test.cpp`).
- **It does not run under MSan or `-fbounds-safety`.** Those builds have no GoogleTest, so only the
  plans of `core_tests/` run there.
- **It checks the bound, not the last digits.** The right plans of the routine cases use at most
  0.084 of their bound, so a loss of precision of one digit can pass. Each case also fails above
  0.25 of the bound, as an alarm, not as the criterion.
- **The full tier runs by hand.** A push runs all test lengths, N ≤ 512, the stress lengths to 4097
  and one bucket of 256 above 512. A bug that only shows at some other N there waits for
  `ctest --preset dev-exit-full` (arm64) or the job `linux-exit` (x86-64).
