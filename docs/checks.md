# Checks

Every check that holds the trusted core (`core/`, `include/fcp/`) to its rules, and the planted bugs
that prove the sanitizer builds still work. The README gives the short version. What these checks do
not cover is in [known-gaps.md](known-gaps.md).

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
[known-gaps.md](known-gaps.md).

## What each check enforces

| Check | What it enforces |
|---|---|
| `core/core_config.h` | force-included into every core file: `#error` on fast-math, finite-math, extended-precision and hosted builds, and on an x86-64 core without `-mfma`; pragmas that turn reassociation, reciprocals and contraction off (the command-line flags are the real control); and a best-effort `#pragma clang poison` list of the common allocation, stdio, process, setjmp and libm names, plain `fma`/`memcpy`, section attributes, inline assembly and the sanitizer and stack-protector opt-out attributes, as a fast compile error. Poisoned names are reserved in the core: they may not appear as any identifier, including variables, fields and attribute arguments (write `__attribute__((__malloc__))`) |
| `-nostdlibinc` on the core | only the compiler's freestanding headers are reachable |
| configure-time guards (`core/CMakeLists.txt`) | no per-source flags on core files (they would come after the core flags); every core source a uniquely named file under `core/`; no object or linked libraries |
| `tools/check_freestanding.sh` | the guarantee behind the poison list: the built core archive calls only `memcpy`/`memset`/`memmove`, the stack protector and, on Darwin, `bzero` (weak references count); it holds no writable or constructor section, judged by ELF section flags or the Mach-O segment rather than by name (`.data`, `.bss`, TLS, `.sdata`, `.init_array`, `__mod_init_func` and custom names alike), and no common symbols; it refuses an archive it cannot read in full, including one with LLVM bitcode members |
| `tools/check_vectorised.sh` | on the release core (macOS, on `main`): each of the 42 out-of-place codelets is present and holds a `.2d` instruction, its vectorised batch loop, except radix 16 with output twiddles, which is scalar by design |
| `checked_core_stands_alone` | the second copy of the core, built with `-fbounds-safety` to time its cost ([architecture-notes.md](architecture-notes.md) §4), defines and needs no `fcp_` name of the first |
| `tools/check_core_rules.sh` | over every file under `core/` and `include/` (except the planner's C++ headers, which no core file may include), after resolving trigraphs, line splices, comments and digraphs: the same poison list (core_config.h's own code included), the freestanding header allowlist, quoted includes that resolve inside `core/` or `include/`, no `#pragma`, `_Pragma` or `__pragma` outside core_config.h except `#pragma once`, no `-fbounds-safety` escape hatch (any name with `unsafe_` in it), no symlinks, and an `#error` guard in every core `.c` file that proves core_config.h was force-included. It needs no build, but it needs clang (`CC`): the pragma and hatch rules run a second time on clang's preprocessed text, where a name that `##` pasted together is whole |
| `tools/check_format.sh` | clang-format 21.1.8 |
| `tools/check_docs.py` | what README.md and `docs/` point at is there, among the files that git tracks: the targets of relative links, their anchors, a "§N" beside a document's name, and paths in backticks and command blocks. Names of files that a run makes later are listed in it with the reason. It does not judge whether what a document says is true |
| `tools/check_provenance.sh` | a best-effort net against the report and its authors' details: no document files by name, no file with a document, archive or image signature, no binary files outside `fuzz/corpus/`, `core_tests/golden/` and `results/fixture/`, no file names with newlines, and no student-ID or course-code shapes in contents (every blob, symlinks and binaries included, read as bytes with NULs removed), paths, messages (every line) or identities. It checks the index (pre-commit hook), each commit message (commit-msg hook), what a push would publish (pre-push hook, `--outgoing`), and every blob at every path it ever had, commit with all its headers, annotated tag (nested ones too), tree that a tag names, and the names of the refs, from any ref (CI, `--history`, after fetching every ref; replace refs are ignored). Any git error fails it |
| `tidy` preset | clang-tidy (bugprone, cert, clang-analyzer); no recursion across all core files, checked on one TU that includes them all (calls through function pointers are not followed). Because of that TU, `static` names and macros must be unique across `core/`: prefix them with the file's name |
| `tools/check_golden.sh` | format v1 is frozen: no golden file and no row of its manifest has changed or gone since the commit that froze it, or since a later release tag |
| `tools/check_frozen.sh` | the model freeze (`docs/prereg.md` §2): from the tag `model-v1` until the tag `freeze-end`, `git diff --quiet model-v1 --` over the prereg's own path list (the build files, `core`, `include`, `ref`, `planner`, `model`, `bench`, `analysis`, the codelet generator and `results/prereg`) on the working tree. It passes, saying why, before `model-v1` exists and once `freeze-end` does; it fails in a shallow clone, which may lack the tags. The self-tests hold its path list equal to the prereg's text |
| `tools/ci_scope.sh` | not a check: whether a push needs all of CI (`docs/prereg.md` §2). A push to main, or a branch as a whole, that changes only `results/raw/`, `results/eval/` or `docs/prereg-provenance.md` runs the diff check and the provenance check alone. When it cannot tell, everything runs. The self-tests hold its three places equal to the prereg's text |
| `tools/check_proofs.sh` | z3 gives each query in `proofs/z3/` the answer its file expects: a lemma has no counterexample, and the controls next to it show that its premises can be met and are needed. The limits in those files are compared with the macros in the core's headers |
| `tools/cbmc_load.py` | CBMC's bounded proof of `fcp_load` (`proofs/cbmc/load_harness.c`), one run for each blob length from 0 to 224 bytes, with any contents and any arena size up to `fcp_arena_size`: every access through the blob pointer stays in the blob, and no byte of it changes; every access through the arena pointer stays in the arena; a smaller arena is refused before anything in it is written; no signed overflow, undefined shift, division by zero or array index out of bounds; every loop ends within the bound the tool gives it, and a plan comes back exactly when the status is `FCP_OK`. No blob shorter than 224 bytes passes H3 and H4, and for those lengths CBMC proves that the checks after the header are not reached, then proves the rest. Controls: CBMC must find a 224-byte blob that loads, a 224-byte blob that passes the header, a write one byte past the arena, and the failure that each of three mutants of the loader puts in |
| `tools/cbmc_exec.py` | CBMC's proof that every element `fcp_execute` reads or writes is inside the buffer, table or stage block that its slot names, for every op that the loader's checks accept, at every size the format allows, with no signed overflow, undefined shift or division by zero, but for four steps that are read (`proofs/cbmc/exec_harness.c`, `proofs/cbmc/codelet_harness.c`). It is in parts, which [guarantee.md](guarantee.md) lists, and [known-gaps.md](known-gaps.md) has what it assumes. Every loop has a bound or an invariant, which CBMC proves, or is one iteration of any number, and a loop that the tool does not know stops it. Controls: each part, each of the six kinds of op and the 12 codelets of radix 2 must reach the place they are about (FRAME has no run of its own for that: it is RUN's program), and each of 69 mutants of the core must be found: CBMC reports the failure that it puts in, or in one case the tool stops at its text. CI runs the loader's parts and the others as two jobs (`--side`) |
| `tools/mutation_sweep.py` | breaks each condition of the loader and the executor, one at a time, and runs the C driver with ASan and UBSan: 788 mutants. 698 are noticed by a test that is named, 86 are not, each with the reason, and 4 are noticed with some compilers only ([mutation-sweep.tsv](mutation-sweep.tsv)). It fails if the list is not today's core, if a mutant that a test noticed now passes, or if one has no reason |
| `core_tests/access_monitor.c` | a ctest of the plain builds: every load and store of the core, built at -O0, while it loads the golden blobs and the corpus and runs the valid ones. The loader reads each byte of the blob once; an op touches only the buffers and tables that it names, reads only elements that were written, and makes the number of accesses that [format.md](format.md) §5 charges it for. Twelve damaged plans must each be reported. `--one` checks a single blob and prints each kind of violation once, for the rule witnesses |
| `core_tests/field_sweep.c` | four ctests of every build but the MSan and fuzz ones: small plans and one op of each shape in the golden blobs, with every field and every two fields at once at their boundary values. Each plan that loads is judged from the blob alone, element by element, with none of the loader's methods: does an op touch what it may not, read what nothing wrote, write an element twice or over what it reads, or leave some of OUT unwritten? Those that are small enough to list also run twice, with other values in the memory that no op wrote. Of 210 million plans 1.48 million load, and none does harm. The ASan/UBSan and `-fbounds-safety` builds run a sixteenth of it. The judge must also object to plans that the loader rejects, or the test fails |
| `tools/field_sweep_control.py` | a ctest of the plain builds: weakens one rule of the loader at a time, in nine ways that the C driver and the access monitor do not notice, and requires the field sweep to find each, with the message that belongs to it. The core as it is must pass the same parts of the sweep |
| `core_tests/thread_test.c` | a ctest of the plain builds: the core, built once more with ThreadSanitizer, runs every golden plan that loads (102 of them, up to W(P) = 2^20) in four threads at once, all on one loaded plan and one input, as `fcp.h` allows. No race may be reported, and every output must be one thread's, bit for bit. Before that, more than 10^4 calls of `fcp_load` and `fcp_execute` must neither allocate nor free. `thread_test_control` shares the work arrays too, and the race must be reported from inside the core |
| `tools/rule_witness.py` | switches off each test of the loader that returns a rule's status (93 tests of the 23 rules), one at a time, and runs that rule's golden blobs through the access monitor. [rule-witnesses.tsv](rule-witnesses.tsv) records, for each, whether the blob is still rejected, runs clean, or is a witness: a plan that the monitor finds wrong, and which part of the guarantee it breaks. It fails if a golden blob does not get its own status without a mutant, or if the table is not today's. [guarantee.md](guarantee.md) reads the results |
| `tools/planner_bugs.py` | puts 23 bugs into the planner's lowerings, each one edit behind a switch, and lowers 24 requests (`tests/planner_bugs.cpp`) with each bug on in turn, with the planner's own checks and without them. The core loads each blob; one that loads is run against the reference and through the access monitor, and one that a rule rejects runs through the monitor again with that rule switched off. [planner-bugs.tsv](planner-bugs.tsv) records every changed outcome. It fails if a request does not plan and run right without a bug (also the ctest `planner_bugs_control`), if a blob that loads trips the monitor, if a bug changes no request, if one of the first 20 gets no plan rejected and no wrong answer, or if the table is not today's. [guarantee.md](guarantee.md) reads the results |
| `fuzz/load.c`, `fuzz/mutate.c` | the load-and-execute fuzz target, with a mutator that knows the format. Every array of a run sits against a guard page, the memory that no op has written holds a different NaN in each of two runs, and the outputs must agree. `tools/run_fuzzers.sh` fails if a short run did not break every rule but W1, and `fuzz/replay.c` runs the same target without libFuzzer, as a ctest of the plain, ASan, MSan and `-fbounds-safety` builds |
| `tools/fuzz_control.py` | switches off the test of one rule of the loader at a time (12 of them) and requires the fuzz target to crash within 400 000 inputs, with one of five random seeds tried in turn, and the core as it is not to with the same seeds. The rules that it finds only slowly or not at all are listed in it, and the golden blobs and the access monitor cover them |
| `tools/selftest.sh` | 364 self-tests of the scripted checks (freestanding, vectorised, instrumented, core flags, core rules, provenance, the bench lock, run_fuzzers, fuzz_campaign, fuzz_control, rule_witness, planner_bugs, mutation_sweep, cbmc_load with a stub in CBMC's place, the lengths and codelet generators, the golden files, the frozen paths, the proofs, formatting, require_tests, the tidy preset, and the hooks), each with a compliant input and the violations it claims to catch, under an isolated git configuration. A case whose fixture cannot be built fails, and the total is checked. What has no self-test yet is listed in [known-gaps.md](known-gaps.md) |

## Git hooks

`git config core.hooksPath tools/hooks` installs the hooks. Before each `git commit` and each
merge commit they check the staged tree, not the working tree, with the staged copy of each
check: provenance, the core rules, and formatting when clang-format 21.1.8 is on `PATH` (CI always
checks it). They also check each commit message. `git revert`, `cherry-pick` and `rebase` run no
pre-commit hook, so before each `git push` the provenance check runs on what the push would publish.
CI's `--history` is the backstop.

