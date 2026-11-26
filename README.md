# fft-cost-planner

A cost-guided FFT planner. A dynamic program picks, at every node of the factorisation tree, the
cheapest of Cooley-Tukey, Good-Thomas, Rader and Bluestein. Its cost model charges memory traffic,
stride, re-indexing, twiddle loads and dispatch as well as arithmetic. The coefficients are fitted
on one set of transform lengths and judged against measured runtimes on lengths the fit never saw.

The planner (C++20) is untrusted. Its output is a flat plan blob that a small C17 core checks
before it runs anything: `fcp_load` validates every memory access a plan can make, and
`fcp_execute` runs a verified plan with no heap, no globals, no recursion and no libm.

**Status: M0 (setup).** The build, the test drivers, the fuzzing toolchain and CI are in place.
Nothing is measured yet. The verifier, the four algorithms and the cost model land in M1–M4; see
[docs/plan.md](docs/plan.md).

## Results

None yet. The test lengths are fixed and pushed as a tag before anything is timed (M1). Every
measurement of a test length is appended to a ledger under `results/raw/`.

## Building

Needs CMake ≥ 3.25, Ninja and clang. On macOS, the `fuzz` preset also needs Homebrew LLVM
(`brew install llvm`) for its libFuzzer archive, and `tidy` needs it for clang-tidy.

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

| Preset | Compiler | What it builds |
|---|---|---|
| `dev` | Apple clang | Debug, every test |
| `release` | Apple clang | Release with `-mcpu=apple-m4`; headline benchmarks use this |
| `asan` | Apple clang | ASan + UBSan on everything |
| `bounds-safety` | Apple clang | the C core with `-fbounds-safety`, tested by the C driver |
| `fuzz` | Apple clang + LLVM libFuzzer | libFuzzer targets with ASan + UBSan |
| `tidy` | Homebrew clang-tidy | clang-tidy on the core, warnings as errors |
| `ci-linux*` | clang 18 | what CI runs on Ubuntu, including MSan |

```bash
tools/run_fuzzers.sh build/fuzz 60
```

### Toolchain notes (macOS 26, Apple M4)

- Homebrew clang 21's AddressSanitizer hangs before `main`, so every sanitizer build uses Apple
  clang.
- Apple clang ships no libFuzzer. The `fuzz` preset compiles with Apple clang's ASan and the same
  coverage flags as `-fsanitize=fuzzer-no-link`, then links LLVM's `libclang_rt.fuzzer_osx.a`.
  `fuzz/canary.c` is a planted heap overflow: `tools/run_fuzzers.sh` fails unless it crashes
  with an ASan report, so a build that silently loses its sanitizer cannot pass.

## Checks

| Check | What it enforces |
|---|---|
| `tools/check_freestanding.sh` | the core archive calls only `memcpy`/`memset`/`memmove` and the stack protector, and has no `.data`, `.bss` or common symbols |
| `tools/check_core_rules.sh` | core source: freestanding headers only; no allocation, stdio, libm or plain `fma()` |
| `tools/check_format.sh` | clang-format 21.1.8 |
| `tools/check_provenance.sh` | no report documents, student IDs or course codes in any commit |
| `core/.clang-tidy` | no recursion in the core |

`git config core.hooksPath tools/hooks` runs the provenance, core-rules and format checks before
every commit.

## Layout

```
include/fcp/  C ABI of the core
core/         the trusted C17 core (freestanding)
core_tests/   plain-C17 test driver for the core: it runs under MSan and -fbounds-safety,
              where GoogleTest cannot
tests/        GoogleTest suite
fuzz/         libFuzzer targets
tools/        CI checks and the pre-commit hook
docs/         plan.md
```

## Origin

This extends a four-author university group report that compared FFT algorithms by transform
length and proposed a decision tree for choosing between them. This repository is my solo
follow-up on the report's future-work item. The report itself is not in this repository.

## Licence

MIT, for the code in this repository. See [LICENSE](LICENSE).
