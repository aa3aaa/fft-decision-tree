# fft-decision-tree

A cost-guided FFT planner. A dynamic program picks, at every node of the factorisation tree, the
cheapest of Cooley-Tukey, Good-Thomas, Rader and Bluestein. Its cost model charges memory traffic,
stride, re-indexing, twiddle loads and dispatch as well as arithmetic. The coefficients are fitted
on one set of transform lengths and judged against measured runtimes on lengths the fit never saw.

The planner (C++20) is untrusted. Its output is a flat plan blob that a small C17 core checks
before it runs anything: `fcp_load` copies the blob once and validates every memory access the
plan can make (the rules are in [docs/format.md](docs/format.md) §6, the guarantee and its
assumptions in [docs/threat-model.md](docs/threat-model.md)), and `fcp_execute` runs a verified
plan with no heap, no globals, no recursion and no libm.

**Status: M1 (core and Cooley-Tukey) done, tagged `v0.1`; M2 (all four algorithms) done, tagged
`v0.2`.** In place and green in CI: plan format v1, now frozen, with its executable specification
(`tools/fmt_model.py`), the verifier and executor, the generated codelets with their footprint table
and its monitor test, the Stockham Cooley-Tukey planner, the double-double reference, the property
tests, the load-and-execute fuzz target and the benchmark harness. The evaluation was pre-registered
first: the tag `prereg-v1` was pushed before the harness timed anything
([docs/prereg-provenance.md](docs/prereg-provenance.md)); the departures since, among them
per-length test-runner durations of test lengths, are in
[docs/prereg-deviations.md](docs/prereg-deviations.md). M1's exit criteria are met: every 7-smooth N
≤ 4096 within the hard error bound 8·u·L, every out-of-place codelet but one pair vectorised, with
`fmla.2d` in the release core (checked in CI by `tools/check_vectorised.sh`), and the harness's A/A
precision within 1%. That last one took seven attempts, all kept under `results/dev/`; the second
never got past its preflight. The first found a harness bug, since fixed. The third to fifth, on 28
Nov, kept 6, 0 and 9 of their 69 lengths, because half to two thirds of their batches ran more than
2% off the preflight's 4.41 GHz P-core frequency, even on an idle machine on AC power. The sixth,
after deviation 4 put a 100 ms spin before every timed batch, kept 55 and still failed coverage. A
diagnostic on 1 Dec (`results/dev/clock-diag-2`) lost no top-band length to the clock with the
battery full and idle, so deviation 5 made an idle battery part of the preflight; that charging
caused the earlier losses is not shown. The seventh, on 2 Dec (`results/dev/m1-aa-7`), the last that
deviation 4 allows, kept 68 of its 69 lengths: mean |a| is 0.28%, with a 95% CI upper end of 0.36%.
M2 added the tree IR and its validator, the direct DFT, exact operation counts, C++ planners for
Good-Thomas, Rader and Bluestein, each checked against its Python model, the composer, which lowers
a tree of any of them nested in any other
([docs/lowerings/composition.md](docs/lowerings/composition.md)), and the three baseline planners.
Its exit criterion is met: every N from 2 to 4096 and the stress lengths are within the bound, by
every family that applies and every baseline (`tests/exit_test.cpp`, run in full on arm64 and x86-64
for the tag). The baselines are B0, the group report's decision tree
([docs/planners/b0.md](docs/planners/b0.md)), B1, which minimises that report's cost formulas as
written ([docs/planners/b1.md](docs/planners/b1.md)), and B1', which minimises exact operation
counts ([docs/planners/b1prime.md](docs/planners/b1prime.md)). M3, the verifier, is under way: the
z3 lemmas about the loader's bounds check, the mutation sweep and the access monitor are in (see the
table under Checks). The cost model comes in M4; see
[docs/plan.md](docs/plan.md). The plan's hours are human-effort estimates; this work is
agent-driven, so its only measure is wall-clock time: M0 took about 6 h on 26 Nov, M1 ran from 26
Nov to 2 Dec, most of it spent waiting for A/A runs on a quiet machine, and M2 from 28 Nov to 3 Dec,
partly beside M1. The estimates for M3 to M5 are left as they are. M2's "context matters" test, a
codelet at its in-parent strides against unit strides, has run once and measured nothing: the Mac was
too busy in every round (`results/dev/m2-context-1`, [docs/context-test.md](docs/context-test.md)).

## Results

None yet. The test lengths are fixed in `results/prereg/lengths.tsv` by the tag `prereg-v1`, and
every measurement of a test length will be appended to a ledger under `results/raw/`. Development
runs on train lengths (such as the A/A check) are kept under `results/dev/`, failed ones included.

## Building

Needs CMake ≥ 3.25, Ninja and clang. On macOS, the `fuzz` preset also needs Homebrew LLVM
(`brew install llvm`) for its libFuzzer archive, and `tidy` needs it for clang-tidy. The scripted checks
`tools/check_proofs.sh` and `tools/selftest.sh` need z3 (`brew install z3`).

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

| Preset | Compiler | What it builds |
|---|---|---|
| `dev` | Apple clang | Debug, every test |
| `release` | Apple clang | Release with `-mcpu=apple-m4`; headline benchmarks use this |
| `asan` | Apple clang | ASan + UBSan on everything, with canaries |
| `bounds-safety` | Apple clang | the C core with `-fbounds-safety`, the C driver and a trap canary |
| `fuzz` | Apple clang + LLVM libFuzzer | libFuzzer targets with ASan + UBSan |
| `tidy` | Homebrew clang-tidy | clang-tidy on the core, warnings as errors |
| `ci-linux*` | clang 18 | what CI runs on Ubuntu, including MSan |

Every routine test preset that builds the GoogleTest suite (`dev`, `release`, `asan`, `ci-linux` and
`ci-linux-asan`; not `bounds-safety` or `ci-linux-msan`) runs a part of the exit sweep: the test
lengths, every N up to 512, one bucket of the larger N, and the stress lengths up to 4097. The rest,
255 buckets and 65537, is in the test preset `dev-exit-full`, and in CI in the job `linux-exit`, on
demand:

```bash
ctest --preset dev-exit-full -j 2
gh workflow run ci --ref <branch> -f exit_full=true
```

The same preset and job also run the loader's bounds arithmetic at 12 bits on every input of one term
(`core_tests/test_corner.c`), which a routine run only samples.

Fuzzing, the fuzzer's control, and the mutation sweep over the core (about 3 minutes of three
processes on the M4):

```bash
tools/run_fuzzers.sh build/fuzz 60
python3 -I tools/fuzz_control.py build/fuzz --jobs 3
cmake --preset asan && python3 -I tools/mutation_sweep.py build/asan --jobs 3
```

The long fuzz run is `.github/workflows/fuzz.yml`, started by hand on GitHub's Linux runners; it runs
`tools/fuzz_campaign.py` on four runners with four processes each.

### Toolchain notes (macOS 26, Apple M4)

- Homebrew clang 21's AddressSanitizer hangs before `main`, so every sanitizer build uses Apple
  clang.
- Apple clang ships no libFuzzer. The `fuzz` preset compiles with Apple clang's ASan and the same
  coverage flags as `-fsanitize=fuzzer-no-link`, then links LLVM's `libclang_rt.fuzzer_osx.a`.

## Null controls

Each sanitizer build carries a planted bug that must be reported, so a build that loses its
sanitizer fails instead of going green.

| Build | Canary | Must report |
|---|---|---|
| `asan`, `ci-linux-asan` | `core_tests/sanitizer_canary.c` | ASan heap-buffer-overflow, UBSan signed overflow |
| `asan`, `ci-linux-asan` | `core_tests/core_ubsan_canary.c` → `core/san_probe.c` (four tests) | UBSan signed overflow, unsigned overflow, implicit conversion and unsigned left shift, each from inside the core |
| `ci-linux-msan` | `core_tests/sanitizer_canary.c` | MSan use of an uninitialised value |
| `fuzz`, `ci-linux-fuzz` | `fuzz/canary.c`, `fuzz/canary_ubsan.c`, `fuzz/canary_core.c` (four targets) | the same reports, under libFuzzer |
| `bounds-safety` | `core_tests/bounds_canary.c` | a `-fbounds-safety` trap on a read past an `FCP_COUNTED_BY` pointer |

Most canaries are separate files, so they prove the toolchain, not the core. These tie the
core's own flags to the result:

- `core/san_probe.c` is a member of the core archive in sanitizer and fuzz builds only. It holds
  one planted bug per UBSan group the core relies on: the default `undefined` group and each
  core-only check in `FCP_CORE_SAN`. Each must be reported, so stripping any group from the core
  target fails the build.
- The bounds canary is compiled with the core target's own compile options, so it traps only if
  the core target got `-fbounds-safety`.
- Configure refuses per-source flags on core files, so what reaches `san_probe.c` and the bounds
  canary reaches every core file. It also requires every core source to be a uniquely named file
  under `core/`, with no object libraries or linked libraries.
- `tools/check_instrumented.sh` requires every member of the core archive to reference the
  sanitizer runtime (`__asan_init` or `__msan_init`), and in fuzz builds every member with code of
  its own to reference the libFuzzer coverage hook. It refuses archives with two members of one
  name, which `nm` cannot tell apart.

CI also checks that each sanitizer option is `ON` in the CMake cache before it builds, and
(`tools/require_tests.sh`) that ctest still registers every canary, so a mistyped or overridden
option cannot quietly build a plain configuration. What these controls do not cover is listed in
[docs/known-gaps.md](docs/known-gaps.md).

## Checks

| Check | What it enforces |
|---|---|
| `core/core_config.h` | force-included into every core file: `#error` on fast-math, finite-math, extended-precision and hosted builds, and on an x86-64 core without `-mfma`; pragmas that turn reassociation, reciprocals and contraction off (the command-line flags are the real control); and a best-effort `#pragma clang poison` list of the common allocation, stdio, process, setjmp and libm names, plain `fma`/`memcpy`, section attributes, inline assembly and the sanitizer and stack-protector opt-out attributes, as a fast compile error. Poisoned names are reserved in the core: they may not appear as any identifier, including variables, fields and attribute arguments (write `__attribute__((__malloc__))`) |
| `-nostdlibinc` on the core | only the compiler's freestanding headers are reachable |
| configure-time guards (`core/CMakeLists.txt`) | no per-source flags on core files (they would come after the core flags); every core source a uniquely named file under `core/`; no object or linked libraries |
| `tools/check_freestanding.sh` | the guarantee behind the poison list: the built core archive calls only `memcpy`/`memset`/`memmove`, the stack protector and, on Darwin, `bzero` (weak references count); it holds no writable or constructor section, judged by ELF section flags or the Mach-O segment rather than by name (`.data`, `.bss`, TLS, `.sdata`, `.init_array`, `__mod_init_func` and custom names alike), and no common symbols; it refuses an archive it cannot read in full, including one with LLVM bitcode members |
| `tools/check_vectorised.sh` | on the release core (macOS job): each of the 42 out-of-place codelets is present and holds a `.2d` instruction, its vectorised batch loop, except radix 16 with output twiddles, which is scalar by design |
| `tools/check_core_rules.sh` | over every file under `core/` and `include/` (except the planner's C++ headers, which no core file may include), after resolving trigraphs, line splices, comments and digraphs: the same poison list (core_config.h's own code included), the freestanding header allowlist, quoted includes that resolve inside `core/` or `include/`, no `#pragma`, `_Pragma` or `__pragma` outside core_config.h except `#pragma once`, no `-fbounds-safety` escape hatch, no symlinks, and an `#error` guard in every core `.c` file that proves core_config.h was force-included. A lexical check that needs no build; macro expansion is left to the compiler |
| `tools/check_format.sh` | clang-format 21.1.8 |
| `tools/check_provenance.sh` | a best-effort net against the report and its authors' details: no document files by name, no file with a document, archive or image signature, no binary files outside `fuzz/corpus/`, `core_tests/golden/` and `results/fixture/`, no file names with newlines, and no student-ID or course-code shapes in contents (every blob, symlinks and binaries included, read as bytes with NULs removed), paths, messages (every line) or identities. It checks the index (pre-commit hook), each commit message (commit-msg hook), and every blob, path, commit message, identity and annotated tag reachable from any ref (CI, `--history`, after fetching every ref; replace refs are ignored). Any git error fails it |
| `tidy` preset | clang-tidy (bugprone, cert, clang-analyzer); no recursion across all core files, checked on one TU that includes them all (calls through function pointers are not followed). Because of that TU, `static` names and macros must be unique across `core/`: prefix them with the file's name |
| `tools/check_golden.sh` | format v1 is frozen: no golden file and no row of its manifest has changed or gone since the commit that froze it, or since a later release tag |
| `tools/check_proofs.sh` | z3 gives each query in `proofs/z3/` the answer its file expects: a lemma has no counterexample, and the controls next to it show that its premises can be met and are needed. The limits in those files are compared with the macros in the core's headers |
| `tools/mutation_sweep.py` | breaks each condition of the loader and the executor, one at a time, and runs the C driver with ASan and UBSan: 788 mutants. 698 are noticed by a test that is named, 86 are not, each with the reason, and 4 are noticed with some compilers only ([docs/mutation-sweep.tsv](docs/mutation-sweep.tsv)). It fails if the list is not today's core, if a mutant that a test noticed now passes, or if one has no reason |
| `core_tests/access_monitor.c` | a ctest of the plain builds: every load and store of the core, built at -O0, while it loads the golden blobs and the corpus and runs the valid ones. The loader reads each byte of the blob once; an op touches only the buffers and tables that it names, reads only elements that were written, and makes the number of accesses that [docs/format.md](docs/format.md) §5 charges it for. Twelve damaged plans must each be reported |
| `fuzz/load.c`, `fuzz/mutate.c` | the load-and-execute fuzz target, with a mutator that knows the format. Every array of a run sits against a guard page, the memory that no op has written holds a different NaN in each of two runs, and the outputs must agree. `tools/run_fuzzers.sh` fails if a short run did not break every rule but W1, and `fuzz/replay.c` runs the same target without libFuzzer, as a ctest of the plain, ASan, MSan and `-fbounds-safety` builds |
| `tools/fuzz_control.py` | switches off the test of one rule of the loader at a time (12 of them) and requires the fuzz target to crash within 400 000 inputs, with one of five random seeds tried in turn, and the core as it is not to with the same seeds. The rules that it finds only slowly or not at all are listed in it, and the golden blobs and the access monitor cover them |
| `tools/selftest.sh` | 190 self-tests of the scripted checks (freestanding, vectorised, instrumented, core flags, core rules, provenance, run_fuzzers, fuzz_campaign, the lengths and codelet generators, the golden files, the proofs, and the hooks), each with a compliant input and the violations it claims to catch, under an isolated git configuration. A case whose fixture cannot be built fails, and the total is checked. What has no self-test yet is listed in [docs/known-gaps.md](docs/known-gaps.md) |

`git config core.hooksPath tools/hooks` installs the hooks. Before each `git commit` and each
merge commit they check the staged tree, not the working tree, with the staged copy of each
check: provenance, the core rules, and formatting when clang-format 21.1.8 is on `PATH` (CI always
checks it). They also check each commit message. `git revert`, `cherry-pick` and `rebase` run no
pre-commit hook; CI's `--history` covers those commits.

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
├── ref/                       # Double-double reference DFT and pre-registered accuracy inputs
├── bench/                     # Benchmark harness, preflight, A/A check, clock diagnostics and
│                              #   context test (macOS only)
├── core_tests/                # Plain-C17 tests of the core, and the sanitizer and bounds canaries
│   └── golden/                # Frozen blobs of plan format v1 and what each must give
├── tests/                     # GoogleTest suite: planner, exit sweep (accuracy), properties, harness
├── fuzz/                      # libFuzzer load-and-execute target and its canaries
│   └── corpus/                # Seed inputs
├── proofs/z3/                 # z3 lemmas about the loader's bounds check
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
│   ├── prereg/                # The frozen transform lengths
│   └── dev/                   # Development runs on train lengths, failed ones included
├── docs/
│   ├── plan.md                # Milestones and design decisions
│   ├── format.md              # Plan format v1 and the verifier's rules
│   ├── threat-model.md        # The guarantee and its assumptions
│   ├── prereg.md              # The pre-registered evaluation; also its deviations and provenance
│   ├── known-gaps.md          # What the checks do not cover
│   ├── lowerings/             # Each algorithm's lowering on paper
│   ├── planners/              # The baselines B0, B1 and B1'
│   └── ...
├── .github/workflows/ci.yml   # CI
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
