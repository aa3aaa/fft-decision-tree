# fft-decision-tree

An FFT planner that chooses its algorithm by predicted cost, and a small C core that will not run a
plan until it has checked every memory access the plan can make.

## How it works

The project has two halves, with a hard line between them.

**The planner** (C++20) decides how to compute a transform of length N. At every node of the
factorisation tree, a dynamic program picks the cheapest of four algorithms: Cooley-Tukey,
Good-Thomas, Rader and Bluestein. Its cost model is meant to charge for what takes time on a real
CPU (memory traffic, strides, re-indexing, twiddle loads and dispatch), not only for arithmetic. The
model's coefficients are fitted on one set of transform lengths and judged against measured runtimes
on lengths the fit never saw.

**The core** (C17) runs the planner's output, and it is the part that is trusted. The planner
writes a plan as a flat blob of bytes. `fcp_load` copies the blob once and checks it against the
rules of the plan format before anything runs. Only a plan that passes reaches `fcp_execute`, which
runs it with no heap, no globals, no recursion and no libm.

```
planner (C++20, untrusted)
    │  plan blob: bytes that may be wrong, or hostile
    ▼
fcp_load (C17): accepts the plan only if every access it can make stays in bounds
    │  verified plan
    ▼
fcp_execute (C17): runs it; no heap, no globals, no recursion, no libm
```

Why split it like this? A plan can come from a cache file on disk, from another process, or from a
bug in the planner's seventeen thousand lines. The aim is that a planner bug can make a plan slow or
wrong, or get it rejected, but can never make the core touch memory outside what it was given. So
memory safety rests on the core alone: under 2,000 lines of hand-written C, plus generated codelets.
To test that, 20 bugs were put into the planner on purpose: the core rejected the plans of 16 of
them, and every other plan they changed gave a wrong answer without touching memory it should not.
The rules are in [docs/format.md](docs/format.md) §6, the threat model in
[docs/threat-model.md](docs/threat-model.md), and the guarantee with its evidence in
[docs/guarantee.md](docs/guarantee.md).

## Where it stands

| Milestone | What it adds | State |
|---|---|---|
| M0 Setup | the repository, CI and the scripted checks | done, `v0.0` |
| M1 Core and Cooley-Tukey | the plan format, verifier and executor, codelets, the Cooley-Tukey planner, a double-double reference, the benchmark harness | done, `v0.1` |
| M2 All four algorithms | Good-Thomas, Rader and Bluestein, a composer that nests them, three baseline planners; plan format v1 frozen | done, `v0.2` |
| M3 Verifier complete | proofs, mutation testing, an access monitor, fuzzing, planner bug injection, the guarantee document | done, `v0.3` |
| M4 Cost model | microbenchmarks, the fitted model, and a test of whether it beats the baselines | model frozen, `model-v1`; the test passed, 9 of 9 conditions |
| M5 Evaluation | the pre-registered measurements on held-out lengths | under way; G and test-B are still to come |

What has been shown so far:

- **Accuracy.** Every N from 2 to 4096, and a set of stress lengths, is within the error bound
  8·u·L, by every algorithm that applies and every baseline planner (`tests/exit_test.cpp`).
- **A timing harness precise to 1%.** Timed twice as separate candidates, the same code gives
  the same answer: the mean difference |a| over 68 lengths is 0.28%, with a 95% CI upper end of
  0.36%. This took seven attempts, because the Mac's CPU clock kept drifting from its expected
  frequency, even when idle; every attempt is kept in `results/dev/`.
- **The tests notice when the core is broken.** Breaking each condition of the core, one at a
  time, gives 788 versions of it. A named test catches 698, 4 more are caught with some compilers
  only, and each of the other 86 has a written reason
  ([docs/mutation-sweep.tsv](docs/mutation-sweep.tsv)).
- **The fuzzer finds holes.** With any one of twelve of the loader's checks switched off, the fuzzer
  finds a bad plan, on macOS and on Linux: eleven of them within 55 000 inputs, the twelfth within a
  few hundred thousand. With all of them on, M3's long run found nothing in 15.74 CPU-hours
  ([results/fuzz/m3-campaign](results/fuzz/m3-campaign/README.md)).
- **The guarantee has its evidence** ([docs/guarantee.md](docs/guarantee.md)). Each clause names
  what shows it: a z3 proof, a test, the fuzzer, or only an argument. For ten of the 23 rules, a
  golden blob would break the guarantee if that rule's test were switched off.

M2's "context matters" test is exploratory and decides nothing. Its second run measured 296 of 308
codelet passes, each at its strides inside a plan against unit strides
([docs/context-test.md](docs/context-test.md)). Where both sides run the same code (238 middle and
last passes), the median ratio is 0.99, with 28 passes slower and 14 faster than the null allows.
Where the code path changes (58 first passes), it is 1.66, with 56 slower and none faster. The null,
two timings of one plan, differed by at most a factor of 1.11.

This work is agent-driven, so the plan's hour estimates do not measure it;
[docs/milestones.md](docs/milestones.md) gives the dates and the details of each milestone, and
[docs/plan.md](docs/plan.md) the full plan.

## Results

<!-- results: written by eval/readme.py from results/eval/, not by hand -->

The cost model's planner is **B2**. It is judged against **B1′-fit**, the same search with fitted
operation counts alone, on lengths that the fit never saw.

- **The gate** asks whether B2's plans are faster than B1′-fit's by more than the noise, which is
  how far two timings of one plan differ. Its 9 conditions are three sessions by three fits of the
  model, each at 95% confidence, and all 9 must hold.
- **G**, the headline, is the share of the gap between B1′-fit's plans and the best plan found that
  B2 closes: 0% is no better than B1′-fit, and 100% is as fast as the best plan found.
- **Test-A** decides. **Test-B**, other lengths timed after the analysis was frozen, only confirms.

| Outcome | As written in `prereg-v1` | With the deviations |
| --- | --- | --- |
| The gate | pass: 9 of 9 conditions, 150 lengths | pass: 9 of 9 conditions, 158 lengths |

- As registered: **The gate passed**: all 9 conditions held, on 150 lengths. In each session, and
  for each fit, B2's plans were faster than B1′-fit's by more than the noise. B1′-fit's time over
  B2's, as a geometric mean over the lengths, was 1.360 to 1.384 across the nine.
- With the deviations: **The gate passed**: all 9 conditions held, on 158 lengths. In each session,
  and for each fit, B2's plans were faster than B1′-fit's by more than the noise. B1′-fit's time
  over B2's, as a geometric mean over the lengths, was 1.370 to 1.396 across the nine.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="results/eval/figures/gate-S-written-dark.svg">
  <img alt="The gate's nine conditions, each with its interval and lower bound" src="results/eval/figures/gate-S-written.svg">
</picture>

Every other outcome is in [the complete tables](results/eval/figures/tables.md),
with the figures beside them. [docs/figures.md](docs/figures.md) says what each one shows.

Still to come: G (slots E1 to E3), and test-B (T1 to T3).

<!-- end of results -->

**How they are made.** The evaluation is pre-registered: the lengths that judge the model are fixed
in `results/prereg/lengths.tsv` by the tag `prereg-v1`, which was pushed before the harness timed
anything. The tag `model-v1` then froze the model, its fits and both builds of the benchmark, before
any of those lengths was timed ([docs/prereg-provenance.md](docs/prereg-provenance.md)). Every
attempt's ledger, void ones included, is pushed to a branch `raw/<slot>` as soon as it ends.
[docs/eval.md](docs/eval.md) §10 has the whole run as commands. Departures from the registered plan
are listed in [docs/prereg-deviations.md](docs/prereg-deviations.md). `eval/readme.py` writes the
part above from the reports. Its sentences for a pass and for a fail were both committed before the
first of these measurements. Development runs on the other lengths, such as the A/A check, are kept
under `results/dev/`, failed ones included.

## Building and testing

You need CMake ≥ 3.25, Ninja and clang. On macOS, the `fuzz` preset also needs Homebrew LLVM
(`brew install llvm`) for its libFuzzer archive, and `tidy` needs it for clang-tidy. The proofs and
the self-tests need z3 (`brew install z3`), and CBMC's proofs need CBMC (`brew install cbmc`), the
executor's z3 too.

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

| Preset | Compiler | What it builds |
|---|---|---|
| `dev` | Apple clang | Debug, every test |
| `release` | Apple clang | Release with `-mcpu=apple-m4`; headline benchmarks use this |
| `release-b2` | Apple clang | `release` with the link order of `fcp_slot` reversed and functions aligned to 64 bytes: the benchmarks' second build |
| `asan` | Apple clang | ASan + UBSan on everything, with canaries |
| `bounds-safety` | Apple clang | the C core with `-fbounds-safety`, the C driver and a trap canary |
| `fuzz` | Apple clang + LLVM libFuzzer | libFuzzer targets with ASan + UBSan |
| `tidy` | Homebrew clang-tidy | clang-tidy on the core, warnings as errors |
| `ci-linux*` | clang 18 | what CI runs on Ubuntu, including MSan |

`git config core.hooksPath tools/hooks` installs the git hooks, which run the provenance, core-rule
and format checks before each commit.

**Longer runs.** The routine test presets run part of the accuracy sweep: the test lengths, every N
up to 512, one bucket of the larger N, and the stress lengths up to 4097. The presets that build the
GoogleTest suite do (`dev`, `release`, `asan`, `ci-linux`, `ci-linux-asan`); `bounds-safety` and
`ci-linux-msan` do not. The rest of the sweep (255 buckets and 65537), and the loader's bounds
arithmetic at 12 bits on every input of one term, run in the test preset `dev-exit-full`, or in CI's
job `linux-exit` on demand:

```bash
ctest --preset dev-exit-full -j 2
gh workflow run ci --ref <branch> -f exit_full=true
```

Fuzzing, the fuzzer's control, and the mutation sweep over the core (about 3 minutes of three
processes on the M4):

```bash
tools/run_fuzzers.sh build/fuzz 60
python3 -I tools/fuzz_control.py build/fuzz --jobs 3
cmake --preset asan && python3 -I tools/mutation_sweep.py build/asan --jobs 3
```

The long fuzz run is `.github/workflows/fuzz.yml`, started by hand on GitHub's Linux runners. It
runs `tools/fuzz_campaign.py` on four runners with four processes each.

**Toolchain notes (macOS 26, Apple M4).** Homebrew clang 21's AddressSanitizer hangs before `main`,
so every sanitizer build uses Apple clang. Apple clang ships no libFuzzer, so the `fuzz` preset
compiles with Apple clang's ASan and the same coverage flags as `-fsanitize=fuzzer-no-link`, then
links LLVM's `libclang_rt.fuzzer_osx.a`.

## How the core is checked

Several independent layers, each run in CI:

- **What the core may use.** It is built freestanding, with compile-time guards and a list of
  forbidden names. After the build, a script checks that the archive calls nothing but `memcpy`,
  `memset`, `memmove` and the stack protector (and `bzero` on macOS), and holds no writable data.
  clang-tidy rules out recursion.
- **Sanitizers that cannot quietly switch off.** ASan, UBSan, MSan and `-fbounds-safety` builds each
  carry a planted bug that must be reported, so a build that loses its sanitizer fails instead of
  passing.
- **A proven bounds check.** z3 lemmas show that the one number the loader compares with a
  buffer's length bounds every address the plan can form, and that 64-bit arithmetic computes it
  exactly. CBMC proves the same of the C code that computes it.
- **A bounded proof of the loader.** CBMC proves that `fcp_load` stays inside the blob and the
  arena, and has no undefined behaviour, for every blob of at most 224 bytes with any contents.
  That bound holds the smallest plans that load: one op, no table.
- **A proof of the bounds at every size.** In parts, CBMC proves the same of `fcp_load` for a blob
  of any length, and that every element `fcp_execute` reads or writes is inside its buffer or
  table, for every op the loader accepts. [docs/guarantee.md](docs/guarantee.md) says what that
  rests on.
- **Mutation testing.** Every condition in the loader and executor is broken in turn, and a test
  must notice, or the reason it does not is written down.
- **An access monitor.** On every golden and corpus plan, it watches each load and store of the
  core and checks it against what the plan allows.
- **Fuzzing.** The fuzzer loads and runs random plans against guard pages, twice with different
  fills, and must find a hole when one of the loader's checks is switched off.
- **A frozen format.** The golden blobs of plan format v1 can only be added to, never changed.

[docs/checks.md](docs/checks.md) has the full list, with what each check enforces, and
[docs/known-gaps.md](docs/known-gaps.md) what the checks do not cover.

## Repository structure

The trusted core is `core/` and its C headers in `include/fcp/`. The planner is untrusted: a plan it
writes runs only after `fcp_load` in `core/load.c` has accepted it. Not every file is shown.

```
fft-decision-tree/
├── include/fcp/
│   ├── fcp.h                  # C ABI of the core
│   ├── annot.h                # Bounds annotations for -fbounds-safety
│   ├── plan.hpp               # Plan format v1 as C++ data, and its byte encoding
│   ├── planner.hpp            # The Cooley-Tukey planner's C++ API
│   └── planner/               # The other planners, trees, operation counts and baselines
├── core/                      # The trusted C17 core (freestanding)
│   ├── load.c                 # fcp_load: the plan verifier
│   ├── exec.c                 # fcp_execute: the executor
│   ├── corner.h               # The verifier's bounds arithmetic
│   ├── core_config.h          # Build-time guards, force-included into every core file
│   └── codelets/              # Fixed-radix DFTs, generated by tools/gen_codelets.py
├── planner/                   # The untrusted C++20 planner
│   ├── stockham.cpp           # Cooley-Tukey; also goodthomas.cpp, rader.cpp, bluestein.cpp
│   ├── compose.cpp            # Lowers a tree of any of them nested in any other
│   ├── b0.cpp                 # Baseline planners; also b1.cpp, b1prime.cpp
│   ├── serialize.cpp          # Writes and parses plan blobs
│   └── ...
├── model/                     # The fit of the cost model's coefficients
├── ref/                       # Double-double reference DFT and pre-registered accuracy inputs
├── bench/                     # Benchmark harness, preflight, A/A check, clock diagnostics, context
│                              #   test, and the evaluation's slots and launcher (macOS only)
├── analysis/                  # The gate and the other pre-registered outcomes, from times tables
├── eval/                      # The evaluation's reports, provenance rows and README section
├── core_tests/                # Plain-C17 tests of the core, and the sanitizer and bounds canaries
│   └── golden/                # Frozen blobs of plan format v1 and what each must give
├── tests/                     # GoogleTest suite: planner, exit sweep (accuracy), properties, harness
├── fuzz/                      # libFuzzer load-and-execute target and its canaries
│   └── corpus/                # Seed inputs
├── proofs/z3/                 # z3 lemmas about the loader's bounds check
├── proofs/cbmc/               # CBMC's harnesses for the proofs of fcp_load and fcp_execute
├── tools/
│   ├── fmt_model.py           # Executable specification of plan format v1
│   ├── lowerings/             # Python model of each lowering, which the C++ is tested against
│   ├── corpus/                # Test cases for those comparisons
│   ├── gen_codelets.py        # Generators; also gen_lengths.py
│   ├── check_*.sh             # The scripted checks
│   ├── selftest.sh            # Self-tests of those checks
│   ├── hooks/                 # Git hooks
│   └── ...
├── results/
│   ├── prereg/                # The frozen transform lengths, fits, plan lists and builds
│   ├── fuzz/                  # The long fuzz runs
│   └── dev/                   # Development runs on train lengths, failed ones included
├── docs/
│   ├── plan.md                # Milestones and design decisions
│   ├── format.md              # Plan format v1 and the verifier's rules
│   ├── threat-model.md        # The attacker, and what is trusted
│   ├── guarantee.md           # The guarantee, clause by clause, with its evidence
│   ├── prereg.md              # The pre-registered evaluation; also its deviations and provenance
│   ├── eval.md                # How the evaluation runs, from `model-v1` to `freeze-end`
│   ├── checks.md              # Every check on the core, and the planted bugs
│   ├── known-gaps.md          # What the checks do not cover
│   ├── milestones.md          # What each milestone delivered, and when
│   ├── related-work.md        # FFTW, SPIRAL, cost models, vDSP and the eBPF verifier
│   ├── lowerings/             # Each algorithm's lowering on paper
│   ├── planners/              # The baselines and the cost model's planner, B2
│   └── ...
├── .github/workflows/
│   ├── ci.yml                 # CI on every push
│   ├── fuzz.yml               # The long fuzz run, started by hand
│   └── tag.yml                # GitHub's record of when a tag is pushed
├── CMakeLists.txt
├── CMakePresets.json          # The presets listed under "Building"
├── README.md
└── LICENSE
```

## Origin

This extends a four-author university group report that compared FFT algorithms by transform
length and proposed a decision tree for choosing between them. This repository is my solo
follow-up on the report's future-work item. The baseline B0 is the group's decision tree and B1 uses
the report's cost formulas, both reproduced with permission and restated in new words. Where exact
counts differ from the report's model is in [docs/planners/b1.md](docs/planners/b1.md) §4, with each
point labelled a stated simplification or a mistake. The report itself is not in this repository.

## Licence

MIT
