# fft-cost-planner

A cost-guided FFT planner. A dynamic program picks, at every node of the factorisation tree, the
cheapest of Cooley-Tukey, Good-Thomas, Rader and Bluestein. Its cost model charges memory traffic,
stride, re-indexing, twiddle loads and dispatch as well as arithmetic. The coefficients are fitted
on one set of transform lengths and judged against measured runtimes on lengths the fit never saw.

The planner (C++20) is untrusted. Its output is a flat plan blob that a small C17 core will check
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

Each sanitizer build carries a planted bug that must be reported, so a build that loses its
sanitizer fails instead of going green.

| Build | Canary | Must report |
|---|---|---|
| `asan`, `ci-linux-asan` | `core_tests/sanitizer_canary.c` | ASan heap-buffer-overflow, UBSan signed overflow |
| `asan`, `ci-linux-asan` | `core_tests/core_ubsan_canary.c` → `core/san_probe.c` | UBSan's unsigned left-shift report, from inside the core |
| `ci-linux-msan` | `core_tests/sanitizer_canary.c` | MSan use of an uninitialised value |
| `fuzz`, `ci-linux-fuzz` | `fuzz/canary.c`, `fuzz/canary_ubsan.c`, `fuzz/canary_core.c` | the same three reports, under libFuzzer |
| `bounds-safety` | `core_tests/bounds_canary.c` | a `-fbounds-safety` trap on a read past an `FCP_COUNTED_BY` pointer |

Most canaries are separate files, so they prove the toolchain, not the core. Three things tie the
core's own flags to the result:

- `core/san_probe.c` is a member of the core archive in sanitizer and fuzz builds only. Its
  planted shift is reported only under the core-only UBSan checks (`unsigned-shift-base` and the
  other flags in `FCP_CORE_SAN`), so stripping UBSan from the core fails the build.
- The bounds canary is compiled with the core target's own compile options, so it traps only if
  the core got `-fbounds-safety`.
- `tools/check_instrumented.sh` requires every member of the core archive to reference the
  sanitizer runtime (`__asan_init` or `__msan_init`), and in fuzz builds every member with code of
  its own to reference the libFuzzer coverage hook.

CI also checks that each sanitizer option is `ON` in the CMake cache before it builds, so a
mistyped option cannot quietly build a plain configuration.

## Checks

| Check | What it enforces |
|---|---|
| `core/core_config.h` | force-included into every core file: `#error` on fast-math, finite-math, extended-precision and hosted builds; FP contraction off and precise FP semantics on; and a best-effort `#pragma clang poison` list of the common allocation, stdio, process, setjmp and libm names, plain `fma`/`memcpy`, section attributes, inline assembly and the no-sanitize attributes, as a fast compile error. Poisoned names are reserved in the core: they may not appear as any identifier, including variables, fields and attribute arguments (write `__attribute__((__malloc__))`) |
| `-nostdlibinc` on the core | only the compiler's freestanding headers are reachable |
| `tools/check_freestanding.sh` | the guarantee behind the poison list: the built core archive calls only `memcpy`/`memset`/`memmove`, the stack protector and, on Darwin, `bzero`; it has no `.data`, `.bss`, TLS or common symbols; it refuses an archive it cannot read in full, including one with LLVM bitcode members |
| `tools/check_core_rules.sh` | the same poison list (core_config.h's own code included), the header allowlist, and no `#pragma` or `_Pragma` outside core_config.h except `#pragma once`, as a line-numbered check that needs no build |
| `tools/check_format.sh` | clang-format 21.1.8 |
| `tools/check_provenance.sh` | a best-effort net against the report and its authors' details: no document files by name, no file with a document, archive or image signature, no binary files outside `fuzz/corpus/`, `core_tests/golden/` and `results/fixture/`, and no student-ID or course-code shapes in contents (binary contents included, with NUL bytes removed), paths, messages or identities. It checks the index (pre-commit hook), each commit message (commit-msg hook), and every blob, path, commit message, identity and annotated tag reachable from any ref (CI, `--history`) |
| `tidy` preset | clang-tidy (bugprone, cert, clang-analyzer); no recursion across all core files, checked on one TU that includes them all (calls through function pointers are not followed). Because of that TU, `static` names and macros must be unique across `core/`: prefix them with the file's name |
| `tools/selftest.sh` | 79 self-tests of the scripted checks (freestanding, instrumented, core flags, core rules, provenance, run_fuzzers and the pre-commit hook), each with a compliant input and the violations it claims to catch. A case whose fixture cannot be built fails, and the total is checked. The tidy preset, check_format.sh and the `#error` guards other than fast-math have no self-test yet |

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
