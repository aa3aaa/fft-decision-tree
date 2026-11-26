# fft-cost-planner

A cost-guided FFT planner. A dynamic program picks, at every node of the factorisation tree, the
cheapest of Cooley-Tukey, Good-Thomas, Rader and Bluestein. Its cost model charges memory traffic,
stride, re-indexing, twiddle loads and dispatch as well as arithmetic. The coefficients are fitted
on one set of transform lengths and judged against measured runtimes on lengths the fit never saw.

The planner (C++20) is untrusted. Its output is a flat plan blob that a small C17 core checks
before it runs anything. From M1, `fcp_load` will validate every memory access a plan can make,
and `fcp_execute` will run a verified plan with no heap, no globals, no recursion and no libm.

**Status: M0 (setup).** The build, the test drivers, the fuzzing toolchain, the checks and their
self-tests, and CI are in place. Nothing is measured yet. The verifier, the four algorithms and the
cost model land in M1–M4; see [docs/plan.md](docs/plan.md).

## Results

None yet. The test lengths will be fixed and pushed as a tag before anything is timed (M1), and
from then on every measurement of a test length is appended to a ledger under `results/raw/`.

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
| `asan` | Apple clang | ASan + UBSan on everything, with canaries |
| `bounds-safety` | Apple clang | the C core with `-fbounds-safety`, the C driver and a trap canary |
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

## Null controls

Each sanitizer build carries a planted bug that must be reported. A build that silently loses its
instrumentation therefore fails instead of going green.

| Build | Canary | Must report |
|---|---|---|
| `asan`, `ci-linux-asan` | `core_tests/sanitizer_canary.c` | ASan heap-buffer-overflow, UBSan signed overflow |
| `ci-linux-msan` | `core_tests/sanitizer_canary.c` | MSan use of an uninitialised value |
| `fuzz`, `ci-linux-fuzz` | `fuzz/canary.c`, `fuzz/canary_ubsan.c` | the same ASan and UBSan reports, under libFuzzer |
| `bounds-safety` | `core_tests/bounds_canary.c` | a `-fbounds-safety` trap on a read past an `FCP_COUNTED_BY` pointer |

The canaries are separate files, so they prove the toolchain, not the core. In the same builds,
`tools/check_instrumented.sh` also requires every member of the core archive to reference the
sanitizer runtime (`__asan_init` or `__msan_init`, plus the libFuzzer coverage hook in fuzz
builds).

## Checks

| Check | What it enforces |
|---|---|
| `core/core_config.h` | force-included into every core file: `#error` on fast-math and hosted builds, and a `#pragma clang poison` list that makes allocation, stdio, setjmp, libm (every precision) and plain `fma`/`memcpy` a compile error |
| `-nostdlibinc` on the core | only the compiler's freestanding headers are reachable |
| `tools/check_freestanding.sh` | the core archive calls only `memcpy`/`memset`/`memmove`, the stack protector and, on Darwin, `bzero`; it has no `.data`, `.bss`, TLS or common symbols; it refuses archives it cannot read |
| `tools/check_core_rules.sh` | the same poison list, plus the header allowlist, as a line-numbered check that needs no build |
| `tools/check_format.sh` | clang-format 21.1.8 |
| `tools/check_provenance.sh` | no report documents, stray binaries, student IDs or course codes: in the index (pre-commit hook), in commit messages (commit-msg hook), and in every commit on every ref (CI, `--history`) |
| `tidy` preset | clang-tidy (bugprone, cert, clang-analyzer); no direct recursion across all core files, checked on one TU that includes them all (calls through function pointers are not followed) |
| `tools/selftest.sh` | 53 self-tests: each check above passes compliant input and fails every violation it claims to catch |

`git config core.hooksPath tools/hooks` installs the hooks. Before every commit they check the
staged tree, not the working tree: provenance, the core rules, and formatting when clang-format
21.1.8 is on `PATH` (CI always checks it). They also check each commit message.

## Layout

```
include/fcp/  C ABI of the core
core/         the trusted C17 core (freestanding)
core_tests/   plain-C17 test driver for the core, the only runner in the MSan build, where
              GoogleTest would need an instrumented libc++; the sanitizer and bounds canaries
tests/        GoogleTest suite
fuzz/         libFuzzer targets and canaries
tools/        checks, their self-tests, the fuzz runner and the git hooks
docs/         plan.md
```

## Origin

This extends a four-author university group report that compared FFT algorithms by transform
length and proposed a decision tree for choosing between them. This repository is my solo
follow-up on the report's future-work item. The report itself is not in this repository.

## Licence

MIT, for the code in this repository. See [LICENSE](LICENSE).
