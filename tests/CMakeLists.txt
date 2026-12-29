include(FetchContent)
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
  URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

add_executable(fcp_tests abi_test.cpp ref_test.cpp codelet_test.cpp)
target_link_libraries(fcp_tests PRIVATE fcp_core fcp_ref GTest::gtest_main)
# The generated codelets' internal interface (core/codelets/codelets.h).
target_include_directories(fcp_tests PRIVATE ${PROJECT_SOURCE_DIR}/core/codelets)
target_compile_options(fcp_tests PRIVATE ${FCP_WARNINGS})
gtest_discover_tests(fcp_tests DISCOVERY_MODE PRE_TEST)

# The planner against tools/lowerings/lower_stockham.py, byte for byte: the corpus is written by
# the model at test time, as a ctest fixture.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(FCP_PLANNER_CORPUS_DIR ${CMAKE_CURRENT_BINARY_DIR}/planner-corpus)
add_test(NAME planner_corpus
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/planner_corpus.py
          ${FCP_PLANNER_CORPUS_DIR})
set_tests_properties(planner_corpus PROPERTIES FIXTURES_SETUP planner_corpus)
add_executable(fcp_planner_tests planner_test.cpp)
target_link_libraries(fcp_planner_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_compile_options(fcp_planner_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_planner_tests PRIVATE
  FCP_PLANNER_CORPUS_DIR_DEFAULT="${FCP_PLANNER_CORPUS_DIR}"
  FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
gtest_discover_tests(fcp_planner_tests DISCOVERY_MODE PRE_TEST
  PROPERTIES FIXTURES_REQUIRED planner_corpus)

# The property tests.
add_executable(fcp_accuracy_tests property_test.cpp)
target_link_libraries(fcp_accuracy_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_compile_options(fcp_accuracy_tests PRIVATE ${FCP_WARNINGS})
# They draw no pre-registered test length (docs/prereg.md section 2).
target_compile_definitions(fcp_accuracy_tests
  PRIVATE FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
gtest_discover_tests(fcp_accuracy_tests DISCOVERY_MODE PRE_TEST)

# ---- M2 ----------------------------------------------------------------------------------------
set(FCP_LENGTHS_TSV ${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv)

# The corpora of the M2 lowerings, written by their models at test time from tools/corpus/
# (empty until each lowering's PR). The three setup tests share one fixture.
set(FCP_CORPUS_GOODTHOMAS_DIR ${CMAKE_CURRENT_BINARY_DIR}/planner-corpus-goodthomas)
add_test(NAME planner_corpus_goodthomas
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/planner_corpus.py
          --family goodthomas ${FCP_CORPUS_GOODTHOMAS_DIR})
set_tests_properties(planner_corpus_goodthomas PROPERTIES FIXTURES_SETUP planner_corpus_m2)
set(FCP_CORPUS_RADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/planner-corpus-rader)
add_test(NAME planner_corpus_rader
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/planner_corpus.py
          --family rader ${FCP_CORPUS_RADER_DIR})
set_tests_properties(planner_corpus_rader PROPERTIES FIXTURES_SETUP planner_corpus_m2)
set(FCP_CORPUS_BLUESTEIN_DIR ${CMAKE_CURRENT_BINARY_DIR}/planner-corpus-bluestein)
add_test(NAME planner_corpus_bluestein
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/planner_corpus.py
          --family bluestein ${FCP_CORPUS_BLUESTEIN_DIR})
set_tests_properties(planner_corpus_bluestein PROPERTIES FIXTURES_SETUP planner_corpus_m2)

# M2's tests in one binary, one source per area and one per line, so each M2 PR touches only its
# own file. Each stub's file holds Scaffold.<Area>IsNotImplemented until its PR replaces it.
add_executable(fcp_m2_tests
  numtheory_test.cpp
  prereg_lengths_test.cpp
  baselines_test.cpp
  builder_test.cpp
  passes_test.cpp
  kernel_fft_test.cpp
  direct_test.cpp
  tree_test.cpp
  validate_test.cpp
  goodthomas_test.cpp
  rader_test.cpp
  bluestein_test.cpp
  compose_test.cpp
  counts_test.cpp
  b1prime_test.cpp
  b1_test.cpp
  b0_test.cpp
)
target_link_libraries(fcp_m2_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
# The planner's internal headers (planner/builder.hpp, planner/passes.hpp), for the builder and
# pass-emitter tests.
target_include_directories(fcp_m2_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_m2_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_m2_tests PRIVATE
  FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}"
  FCP_CORPUS_GOODTHOMAS_DIR="${FCP_CORPUS_GOODTHOMAS_DIR}"
  FCP_CORPUS_RADER_DIR="${FCP_CORPUS_RADER_DIR}"
  FCP_CORPUS_BLUESTEIN_DIR="${FCP_CORPUS_BLUESTEIN_DIR}")
# A case whose suite name ends in ExitFull (say TEST(B1primeExitFull, PlansEveryPreregLength)) is
# too slow for routine runs: it gets the label exit-full, which the routine test presets exclude
# and only dev-exit-full and ci-linux-exit-full run (CMakePresets.json), so an M2 PR can add one in
# its own file without touching this list. CI's linux-clang job checks the split by listing both
# presets (ci.yml).
gtest_discover_tests(fcp_m2_tests DISCOVERY_MODE PRE_TEST
  TEST_FILTER "-*ExitFull.*"
  PROPERTIES FIXTURES_REQUIRED planner_corpus_m2)
gtest_discover_tests(fcp_m2_tests DISCOVERY_MODE PRE_TEST
  TEST_FILTER "*ExitFull.*"
  PROPERTIES FIXTURES_REQUIRED planner_corpus_m2 LABELS exit-full TIMEOUT 600)

# M2's exit criterion: one source, two binaries, because gtest_discover_tests properties apply
# to a whole binary. The routine test presets exclude the label exit-full; dev-exit-full and
# ci-linux-exit-full run only it (CMakePresets.json). Both compile the planner's pass list
# (planner/passes.hpp) into their trees.
#
# TIMEOUT overrides the presets' 120 s for every case here: the one case over the test lengths may
# not be split (docs/prereg.md section 2), and no case may be judged by what it took.
#
# NO_PRETTY_VALUES keeps a case's name the same under every CMake: without it, the older one on the
# CI runners adds "# GetParam() = ..." to the name, and CI's list of expected cases misses them.
add_executable(fcp_exit_tests exit_test.cpp)
target_link_libraries(fcp_exit_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_include_directories(fcp_exit_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_exit_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_exit_tests PRIVATE
  FCP_EXIT_FULL=0
  FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_exit_tests DISCOVERY_MODE PRE_TEST
  NO_PRETTY_VALUES
  PROPERTIES LABELS exit-sample TIMEOUT 600)
add_executable(fcp_exit_full_tests exit_test.cpp exit_reference_test.cpp)
target_link_libraries(fcp_exit_full_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_include_directories(fcp_exit_full_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_exit_full_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_exit_full_tests PRIVATE
  FCP_EXIT_FULL=1
  FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
# The naive sums over the 154 test lengths are one case too, with over 9 times the work (n^2 times
# inputs) of a sweep bucket.
gtest_discover_tests(fcp_exit_full_tests DISCOVERY_MODE PRE_TEST
  NO_PRETTY_VALUES
  TEST_FILTER "-ExitM2Full.ReferenceAgreesOnTheTestLengths"
  PROPERTIES LABELS exit-full TIMEOUT 600)
gtest_discover_tests(fcp_exit_full_tests DISCOVERY_MODE PRE_TEST
  NO_PRETTY_VALUES
  TEST_FILTER "ExitM2Full.ReferenceAgreesOnTheTestLengths"
  PROPERTIES LABELS exit-full TIMEOUT 1800)

# ---- M4 ----------------------------------------------------------------------------------------

# The cost model (docs/planners/b2.md): features, the DP's pieces, B2, B2⁻, B1′-fit, fcp explain.
# On train and unlisted lengths only (docs/prereg.md section 2).
add_executable(fcp_model_tests model_test.cpp)
target_link_libraries(fcp_model_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_include_directories(fcp_model_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_model_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_model_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_model_tests DISCOVERY_MODE PRE_TEST)

# The plans B2 searches (docs/planners/plan-space.md): the counting DP, enumeration by rank, the
# uniform draw, and B2's minimum over every plan of small lengths. B2 runs on train and unlisted
# lengths only (docs/prereg.md section 2).
add_executable(fcp_space_tests plan_space_test.cpp)
target_link_libraries(fcp_space_tests PRIVATE fcp_planner fcp_ref GTest::gtest_main)
target_include_directories(fcp_space_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_space_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_space_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_space_tests DISCOVERY_MODE PRE_TEST)

# B3m's DP (docs/planners/b3m.md) under a stand-in timer whose times are B2's predictions: the
# minimum over every plan with B3m's convolution lengths, pieces timed once, ties at the root.
# Nothing is timed; train and unlisted lengths only.
add_executable(fcp_b3m_tests b3m_test.cpp piece_plans_test.cpp)
target_link_libraries(fcp_b3m_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_include_directories(fcp_b3m_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_b3m_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_b3m_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_b3m_tests DISCOVERY_MODE PRE_TEST)

# The search behind Stage B's top 16 (docs/planners/top-plans.md): (cost, rank) order, exactly,
# against a brute force over the plan space.
add_executable(fcp_top_plans_tests top_plans_test.cpp)
target_link_libraries(fcp_top_plans_tests PRIVATE fcp_planner GTest::gtest_main)
target_include_directories(fcp_top_plans_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_top_plans_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_top_plans_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_top_plans_tests DISCOVERY_MODE PRE_TEST)

# Stage B's random plans (planner/random_plans.hpp, docs/fit.md section 4): the rule against a
# simulation over every tree of small lengths, and uniformity.
add_executable(fcp_random_plans_tests random_plans_test.cpp)
target_link_libraries(fcp_random_plans_tests PRIVATE fcp_planner fcp_ref GTest::gtest_main)
target_include_directories(fcp_random_plans_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_random_plans_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_random_plans_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_random_plans_tests DISCOVERY_MODE PRE_TEST)

# Stage B's neighbours (planner/neighbours.hpp, docs/planners/neighbours.md): each place against
# every tree of small lengths, uniformity, and the rule against a simulation at train lengths.
add_executable(fcp_neighbours_tests neighbours_test.cpp)
target_link_libraries(fcp_neighbours_tests PRIVATE fcp_planner fcp_ref GTest::gtest_main)
target_include_directories(fcp_neighbours_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_neighbours_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_neighbours_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_neighbours_tests DISCOVERY_MODE PRE_TEST)

# Stage B's sample (planner/sample.hpp, docs/planners/sample.md): each seed's list and the union.
add_executable(fcp_sample_tests sample_test.cpp)
target_link_libraries(fcp_sample_tests PRIVATE fcp_planner fcp_ref GTest::gtest_main)
target_include_directories(fcp_sample_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_sample_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_sample_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_sample_tests DISCOVERY_MODE PRE_TEST)

# The fits' numerics on synthetic data (docs/fit.md): NNLS, ridge, folds, VIF merges.
add_executable(fcp_fit_tests fit_test.cpp)
target_link_libraries(fcp_fit_tests PRIVATE fcp_model GTest::gtest_main)
target_compile_options(fcp_fit_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_fit_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_fit_tests DISCOVERY_MODE PRE_TEST)

# The M4 gate's analysis (docs/gate.md), and the three fixtures of docs/prereg.md section 5: the
# gate must fail when B1′-fit and B2 share every plan, pass on a planted effect, and its bootstrap
# must match the separate stdlib Python one to a relative 1e-12. The fixtures are what
# analysis/gen_fixtures.py writes.
add_executable(fcp_gate_tests gate_test.cpp)
target_link_libraries(fcp_gate_tests PRIVATE fcp_analysis GTest::gtest_main)
target_compile_options(fcp_gate_tests PRIVATE ${FCP_WARNINGS})
gtest_discover_tests(fcp_gate_tests DISCOVERY_MODE PRE_TEST)
set(FCP_FIXTURES ${PROJECT_SOURCE_DIR}/results/fixture)
add_test(NAME gate_fixture_shared_plans_fail
  COMMAND fcp_gate --times ${FCP_FIXTURES}/gate-shared.tsv --expect fail)
add_test(NAME gate_fixture_shared_plans_pass_no_condition
  COMMAND fcp_gate --times ${FCP_FIXTURES}/gate-shared.tsv --expect none)
add_test(NAME gate_fixture_planted_effect_is_no_null_control
  COMMAND fcp_gate --times ${FCP_FIXTURES}/gate-planted.tsv --expect none)
set_tests_properties(gate_fixture_planted_effect_is_no_null_control PROPERTIES WILL_FAIL TRUE)
add_test(NAME gate_fixture_planted_effect_passes
  COMMAND fcp_gate --times ${FCP_FIXTURES}/gate-planted.tsv --expect pass)
add_test(NAME gate_fixture_bootstrap_matches_python
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/analysis/bootstrap.py
          --check $<TARGET_FILE:fcp_gate> ${FCP_FIXTURES}/gate-bootstrap.tsv)
add_test(NAME gate_fixtures_are_generated
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/analysis/gen_fixtures.py --check)

# The outcomes of docs/prereg.md section 6 (docs/outcomes.md) on made-up tables.
add_executable(fcp_outcomes_tests outcomes_test.cpp)
target_link_libraries(fcp_outcomes_tests PRIVATE fcp_analysis GTest::gtest_main)
target_compile_options(fcp_outcomes_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_outcomes_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_outcomes_tests DISCOVERY_MODE PRE_TEST)
# The figures and tables of docs/figures.md, from the real reports on made-up tables.
add_test(NAME plot_draws_the_reports
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/plot_test.py
          $<TARGET_FILE:fcp_gate> $<TARGET_FILE:fcp_outcomes>)
# The evaluation's tools (docs/eval.md section 10): a set's reports, the provenance rows, the
# README's results, and the command that opens a set. eval_readme_is_current checks this checkout's
# own README against results/eval/.
add_test(NAME eval_reports_of_a_set
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/eval_reports_test.py
          $<TARGET_FILE:fcp_gate> $<TARGET_FILE:fcp_outcomes>)
add_test(NAME eval_provenance_rows
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/eval_provenance_test.py)
add_test(NAME eval_readme_results
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/eval_readme_test.py
          $<TARGET_FILE:fcp_gate> $<TARGET_FILE:fcp_outcomes>)
add_test(NAME eval_open_set_in_order
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/eval_open_set_test.py
          $<TARGET_FILE:fcp_gate> $<TARGET_FILE:fcp_outcomes>)
# The outcomes worked out a second time (docs/outcomes.md section 10).
add_test(NAME eval_recheck_agrees
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tests/eval_recheck_test.py
          $<TARGET_FILE:fcp_gate> $<TARGET_FILE:fcp_outcomes>)
add_test(NAME eval_readme_is_current
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/eval/readme.py --check)

# The accuracy check of docs/prereg.md section 4 over a plan list (docs/accuracy.md): fcp_accuracy,
# which step 2 of the model freeze runs to write accuracy-model-v1.tsv, and its tests on train
# lengths.
add_executable(fcp_accuracy plan_accuracy_main.cpp)
target_link_libraries(fcp_accuracy PRIVATE fcp_planner fcp_core fcp_ref)
target_compile_options(fcp_accuracy PRIVATE ${FCP_WARNINGS})
add_executable(fcp_plan_accuracy_tests plan_accuracy_test.cpp)
target_link_libraries(fcp_plan_accuracy_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_include_directories(fcp_plan_accuracy_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_plan_accuracy_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_plan_accuracy_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_plan_accuracy_tests DISCOVERY_MODE PRE_TEST)

# The audit sample of docs/prereg.md section 6 (planner/audit.hpp). Untimed; the test lengths only in
# one aggregate case.
add_executable(fcp_audit_tests audit_test.cpp)
target_link_libraries(fcp_audit_tests PRIVATE fcp_planner fcp_ref GTest::gtest_main)
target_include_directories(fcp_audit_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
target_compile_options(fcp_audit_tests PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_audit_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
gtest_discover_tests(fcp_audit_tests DISCOVERY_MODE PRE_TEST)

# The generator of the golden blobs (core_tests/golden/README.md). Built with the tests, so that a
# change to the planner's interface cannot leave it broken.
add_executable(fcp_golden_gen golden_gen.cpp)
target_link_libraries(fcp_golden_gen PRIVATE fcp_planner fcp_core fcp_ref)
target_compile_options(fcp_golden_gen PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_golden_gen PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
# The committed files against today's planner, tables and reference.
add_test(NAME golden_matches_planner
  COMMAND fcp_golden_gen --check ${PROJECT_SOURCE_DIR}/core_tests/golden)

# The harness of the planner bug injection (tools/planner_bugs.py builds it again with the bugs).
# Built here with today's planner, every request must plan and run right: the control.
add_executable(fcp_planner_bugs planner_bugs.cpp)
target_link_libraries(fcp_planner_bugs PRIVATE fcp_planner fcp_core fcp_ref)
target_compile_options(fcp_planner_bugs PRIVATE ${FCP_WARNINGS})
target_compile_definitions(fcp_planner_bugs PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
add_test(NAME planner_bugs_control COMMAND fcp_planner_bugs)

# The harness tests, macOS only like the harness.
if(APPLE)
  add_executable(fcp_bench_tests bench_test.cpp)
  # fcp_planner gives the plan_factory tests their blobs.
  target_link_libraries(fcp_bench_tests PRIVATE fcp_bench fcp_planner GTest::gtest_main)
  target_compile_options(fcp_bench_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_bench_tests DISCOVERY_MODE PRE_TEST)
  # The vDSP wrapper on train lengths, against §4's reference: it runs vDSP, and times nothing.
  add_executable(fcp_vdsp_tests vdsp_test.cpp)
  target_link_libraries(fcp_vdsp_tests PRIVATE fcp_vdsp_lib fcp_planner fcp_core fcp_ref
                                                GTest::gtest_main)
  target_compile_options(fcp_vdsp_tests PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_vdsp_tests PRIVATE FCP_LENGTHS_TSV="${FCP_LENGTHS_TSV}")
  gtest_discover_tests(fcp_vdsp_tests DISCOVERY_MODE PRE_TEST)
  # vDSP's error column (docs/vdsp.md section 4), which step 2 of the model freeze runs.
  add_executable(fcp_vdsp_accuracy vdsp_accuracy_main.cpp)
  target_link_libraries(fcp_vdsp_accuracy PRIVATE fcp_freeze_lib fcp_vdsp_lib fcp_planner fcp_core
                                                  fcp_ref)
  target_compile_options(fcp_vdsp_accuracy PRIVATE ${FCP_WARNINGS})
  # fcp_clockdiag's logic and runners, with fakes only: nothing here times a transform.
  add_executable(fcp_clockdiag_tests clockdiag_test.cpp)
  target_link_libraries(fcp_clockdiag_tests PRIVATE fcp_clockdiag_lib GTest::gtest_main)
  target_compile_options(fcp_clockdiag_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_clockdiag_tests DISCOVERY_MODE PRE_TEST)
  # fcp_clockdiag2's logic and driver, with fakes only: nothing here times a transform.
  add_executable(fcp_clockdiag2_tests clockdiag2_test.cpp)
  # fcp_planner gives the order test fcp_aa's sentinel blob.
  target_link_libraries(fcp_clockdiag2_tests PRIVATE fcp_clockdiag2_lib fcp_planner GTest::gtest_main)
  target_compile_options(fcp_clockdiag2_tests PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_clockdiag2_tests PRIVATE
    FCP_AA6_LEDGER="${PROJECT_SOURCE_DIR}/results/dev/m1-aa-6/ledger.tsv")
  gtest_discover_tests(fcp_clockdiag2_tests DISCOVERY_MODE PRE_TEST)
  # fcp_context's gate, plans and driver, with fakes only: it runs transforms, and times none.
  add_executable(fcp_context_tests context_test.cpp)
  target_link_libraries(fcp_context_tests PRIVATE fcp_context_lib fcp_core GTest::gtest_main)
  target_compile_options(fcp_context_tests PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_context_tests PRIVATE
    FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
  gtest_discover_tests(fcp_context_tests DISCOVERY_MODE PRE_TEST)
  # fcp_micro's grid, plans, loops and driver, with fakes only: it runs plans and loops, and times
  # none.
  add_executable(fcp_micro_tests micro_test.cpp)
  target_link_libraries(fcp_micro_tests PRIVATE fcp_micro_lib fcp_core GTest::gtest_main)
  target_compile_options(fcp_micro_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_micro_tests DISCOVERY_MODE PRE_TEST)
  # The Stage A prior on made-up cases.tsv files: it plans Stage A's cases, and times none.
  add_executable(fcp_prior_tests prior_test.cpp)
  target_link_libraries(fcp_prior_tests PRIVATE fcp_prior_lib GTest::gtest_main)
  target_compile_options(fcp_prior_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_prior_tests DISCOVERY_MODE PRE_TEST)
  # The bend-point rule on made-up cases.tsv files: it plans Stage A's bw.copy cases, and times
  # none.
  add_executable(fcp_bends_tests bends_test.cpp)
  target_link_libraries(fcp_bends_tests PRIVATE fcp_prior_lib GTest::gtest_main)
  target_compile_options(fcp_bends_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_bends_tests DISCOVERY_MODE PRE_TEST)
  # fcp_stageb's plan list, rows and driver, with fakes only: it lowers train plans, and times and
  # runs none.
  add_executable(fcp_stageb_tests stageb_test.cpp)
  target_link_libraries(fcp_stageb_tests PRIVATE fcp_stageb_lib GTest::gtest_main)
  target_include_directories(fcp_stageb_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_definitions(fcp_stageb_tests PRIVATE
    FCP_VDSP_RULE_PLANS="${PROJECT_SOURCE_DIR}/bench/vdsp_rule_plans.tsv"
    FCP_BOUNDS_PLANS="${PROJECT_SOURCE_DIR}/bench/bounds_plans.tsv"
    FCP_E1_LENGTHS="${PROJECT_SOURCE_DIR}/results/dev/rehearsal-lists/e1-lengths.txt"
    FCP_S1_LIST="${PROJECT_SOURCE_DIR}/results/dev/rehearsal-lists/s1.tsv")
  target_compile_options(fcp_stageb_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_stageb_tests DISCOVERY_MODE PRE_TEST)
  # The core with -fbounds-safety beside the core without (bench/bounds.hpp), where the build has
  # both: the same bits, the checks live, and no function of one called by the other. It times
  # nothing.
  if(TARGET fcp_bounds_lib)
    add_executable(fcp_bounds_tests bounds_test.cpp)
    target_link_libraries(fcp_bounds_tests PRIVATE fcp_stageb_lib fcp_bounds_lib GTest::gtest_main)
    target_compile_definitions(fcp_bounds_tests
      PRIVATE FCP_BOUNDS_PLANS="${PROJECT_SOURCE_DIR}/bench/bounds_plans.tsv")
    target_compile_options(fcp_bounds_tests PRIVATE ${FCP_WARNINGS})
    gtest_discover_tests(fcp_bounds_tests DISCOVERY_MODE PRE_TEST)
    # Every fcp_ name that the archive defines or needs is a renamed one. One left out would be
    # linked to fcp_core's, and the session would time the wrong code without a sign of it.
    add_test(NAME checked_core_stands_alone COMMAND sh -c
      "! nm \"$0\" | grep -E ' [TU] _fcp_' | grep -v ' _fcp_checked_' && nm \"$0\" | grep -q ' T _fcp_checked_execute$'"
      $<TARGET_FILE:fcp_core_checked>)
  endif()
  # fcp_slot's list, candidates, void rules and driver on a fake clock: it lowers train plans, and
  # times nothing.
  add_executable(fcp_slot_tests slot_test.cpp slot_list_test.cpp accuracy_file_test.cpp)
  target_link_libraries(fcp_slot_tests PRIVATE fcp_slot_lib GTest::gtest_main)
  target_include_directories(fcp_slot_tests PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_slot_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_slot_tests DISCOVERY_MODE PRE_TEST)
  # The launcher on fake hooks, then its real hooks: a shell child with the handshake, and git's
  # plumbing against a bare repository in a temporary directory. It runs no fcp_slot.
  add_executable(fcp_launch_tests launch_test.cpp rule_d_test.cpp eval_rules_test.cpp
    eval_world_test.cpp)
  target_link_libraries(fcp_launch_tests PRIVATE fcp_launch_lib GTest::gtest_main)
  target_compile_definitions(fcp_launch_tests
    PRIVATE FCP_PROVENANCE_SCRIPT="${PROJECT_SOURCE_DIR}/tools/check_provenance.sh")
  target_compile_options(fcp_launch_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_launch_tests DISCOVERY_MODE PRE_TEST)
  # The ledger reader on attempts that run_slot makes on the fake machine, and on files changed by
  # hand; in eval mode, from a bare repository in a temporary directory. It lowers small train
  # plans, and times nothing.
  add_executable(fcp_reader_tests reader_test.cpp)
  target_link_libraries(fcp_reader_tests PRIVATE fcp_reader_lib GTest::gtest_main)
  target_compile_definitions(fcp_reader_tests
    PRIVATE FCP_PROVENANCE_SCRIPT="${PROJECT_SOURCE_DIR}/tools/check_provenance.sh")
  target_compile_options(fcp_reader_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_reader_tests DISCOVERY_MODE PRE_TEST)
  # The model freeze, on a bare repository in a temporary directory and a made-up length table: it
  # plans and lowers small train plans, and times nothing.
  add_executable(fcp_freeze_tests freeze_test.cpp)
  target_link_libraries(fcp_freeze_tests PRIVATE fcp_freeze_lib fcp_core fcp_ref GTest::gtest_main)
  target_compile_definitions(fcp_freeze_tests
    PRIVATE FCP_PROVENANCE_SCRIPT="${PROJECT_SOURCE_DIR}/tools/check_provenance.sh")
  target_compile_options(fcp_freeze_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_freeze_tests DISCOVERY_MODE PRE_TEST)
  # B3m's and B4's in-context timer with a fake clock: it runs piece plans, and times nothing.
  add_executable(fcp_in_context_tests in_context_test.cpp)
  target_link_libraries(fcp_in_context_tests PRIVATE fcp_in_context_lib GTest::gtest_main)
  target_compile_definitions(fcp_in_context_tests PRIVATE
    FCP_THETA0="${PROJECT_SOURCE_DIR}/results/dev/stage-a-prior/theta0.txt")
  target_compile_options(fcp_in_context_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_in_context_tests DISCOVERY_MODE PRE_TEST)
  # fcp_fit on made-up times: it lowers train plans and fits, and times nothing.
  add_executable(fcp_fits_tests fits_test.cpp)
  target_link_libraries(fcp_fits_tests PRIVATE fcp_fits_lib GTest::gtest_main)
  target_compile_options(fcp_fits_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_fits_tests DISCOVERY_MODE PRE_TEST)
endif()
