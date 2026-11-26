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
  FCP_PLANNER_CORPUS_DIR_DEFAULT="${FCP_PLANNER_CORPUS_DIR}")
gtest_discover_tests(fcp_planner_tests DISCOVERY_MODE PRE_TEST
  PROPERTIES FIXTURES_REQUIRED planner_corpus)

# M1's exit criterion (one test per 7-smooth n <= 4096) and the property tests.
add_executable(fcp_accuracy_tests accuracy_test.cpp property_test.cpp)
target_link_libraries(fcp_accuracy_tests PRIVATE fcp_planner fcp_core fcp_ref GTest::gtest_main)
target_compile_options(fcp_accuracy_tests PRIVATE ${FCP_WARNINGS})
# The accuracy test runs the pre-registered test lengths in one case (docs/prereg.md section 2).
target_compile_definitions(fcp_accuracy_tests
  PRIVATE FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
gtest_discover_tests(fcp_accuracy_tests DISCOVERY_MODE PRE_TEST)

# The harness tests, macOS only like the harness.
if(APPLE)
  add_executable(fcp_bench_tests bench_test.cpp)
  target_link_libraries(fcp_bench_tests PRIVATE fcp_bench GTest::gtest_main)
  target_compile_options(fcp_bench_tests PRIVATE ${FCP_WARNINGS})
  gtest_discover_tests(fcp_bench_tests DISCOVERY_MODE PRE_TEST)
endif()
