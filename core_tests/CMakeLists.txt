# Plain-C17 driver for the core's tests: the only test runner in the MSan build, where GoogleTest
# would need an instrumented libc++, so it must stay free of C++.
add_executable(fcp_core_tests driver.c test_status.c test_corner.c test_load.c test_golden.c)
target_link_libraries(fcp_core_tests PRIVATE fcp_core m)
# test_corner.c defines core/corner.h's arithmetic at other widths.
target_include_directories(fcp_core_tests PRIVATE ${PROJECT_SOURCE_DIR}/core)
# -Wmissing-prototypes: an FCPT_CASE missing from FCPT_CASES has no prototype, so a case that
# would never run is a build error.
target_compile_options(fcp_core_tests PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes -Wmissing-prototypes)
add_test(NAME core_tests COMMAND fcp_core_tests)
# core/corner.h at 12 bits on all 2^36 inputs of one term, in 16 slices.
foreach(_k RANGE 15)
  add_test(NAME corner_12_bits_full_${_k} COMMAND fcp_core_tests corner_12_bits)
  set_tests_properties(corner_12_bits_full_${_k} PROPERTIES
    LABELS exit-full ENVIRONMENT FCP_CORNER_SLICE=${_k})
endforeach()

# The differential corpus for load_corpus_matches_model (test_load.c), from tools/fmt_model.py.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(FCP_CORPUS_DIR ${CMAKE_CURRENT_BINARY_DIR}/load-corpus)
add_test(NAME load_corpus
  COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/load_corpus.py ${FCP_CORPUS_DIR})
set_tests_properties(load_corpus PROPERTIES FIXTURES_SETUP load_corpus)
set_tests_properties(core_tests PROPERTIES FIXTURES_REQUIRED load_corpus)
target_compile_definitions(fcp_core_tests PRIVATE FCP_CORPUS_DIR_DEFAULT="${FCP_CORPUS_DIR}")

# The committed golden blobs, for golden_blobs and golden_op_limit (test_golden.c). The fixture
# above checks the same files against the model (check_golden in tools/load_corpus.py).
target_compile_definitions(fcp_core_tests PRIVATE
  FCP_GOLDEN_DIR_DEFAULT="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# Null controls for the sanitizer builds: a planted bug per sanitizer that must be reported, and a
# check that the core archive itself (not only the test binaries) carries the instrumentation.
set(_fcp_canary_env "ASAN_OPTIONS=abort_on_error=0:detect_leaks=0"
                    "UBSAN_OPTIONS=abort_on_error=0:halt_on_error=1:print_stacktrace=1"
                    "MSAN_OPTIONS=abort_on_error=0")
if(FCP_SANITIZE OR FCP_MSAN)
  add_executable(fcp_sanitizer_canary sanitizer_canary.c)
endif()
if(FCP_SANITIZE)
  add_test(NAME canary_asan COMMAND fcp_sanitizer_canary asan)
  set_tests_properties(canary_asan PROPERTIES
    PASS_REGULAR_EXPRESSION "AddressSanitizer: heap-buffer-overflow" ENVIRONMENT "${_fcp_canary_env}")
  add_test(NAME canary_ubsan COMMAND fcp_sanitizer_canary ubsan)
  set_tests_properties(canary_ubsan PROPERTIES
    PASS_REGULAR_EXPRESSION "runtime error: signed integer overflow" ENVIRONMENT "${_fcp_canary_env}")
  add_test(NAME core_is_instrumented
    COMMAND ${PROJECT_SOURCE_DIR}/tools/check_instrumented.sh $<TARGET_FILE:fcp_core> __asan_init)
  # The core's own planted bugs, one per UBSan group (core/san_probe.h): each report proves that
  # group reached the core target.
  add_executable(fcp_core_ubsan_canary core_ubsan_canary.c)
  target_link_libraries(fcp_core_ubsan_canary PRIVATE fcp_core)
  target_include_directories(fcp_core_ubsan_canary PRIVATE ${PROJECT_SOURCE_DIR}/core)
  foreach(_probe "add|runtime error: signed integer overflow"
                 "inc|runtime error: unsigned integer overflow"
                 "narrow|runtime error: implicit conversion from type"
                 "shl1|runtime error: left shift of")
    string(REPLACE "|" ";" _probe "${_probe}")
    list(GET _probe 0 _mode)
    list(GET _probe 1 _want)
    add_test(NAME canary_core_${_mode} COMMAND fcp_core_ubsan_canary ${_mode})
    set_tests_properties(canary_core_${_mode} PROPERTIES
      PASS_REGULAR_EXPRESSION "${_want}" ENVIRONMENT "${_fcp_canary_env}")
  endforeach()
endif()
if(FCP_MSAN)
  add_test(NAME canary_msan COMMAND fcp_sanitizer_canary msan)
  set_tests_properties(canary_msan PROPERTIES
    PASS_REGULAR_EXPRESSION "MemorySanitizer: use-of-uninitialized-value" ENVIRONMENT "${_fcp_canary_env}")
  add_test(NAME core_is_instrumented
    COMMAND ${PROJECT_SOURCE_DIR}/tools/check_instrumented.sh $<TARGET_FILE:fcp_core> __msan_init)
endif()

if(FCP_BOUNDS_SAFETY)
  add_executable(fcp_bounds_canary bounds_canary.c)
  target_include_directories(fcp_bounds_canary PRIVATE ${PROJECT_SOURCE_DIR}/include)
  # Built with the core's own options, so the trap proves -fbounds-safety reached the core target
  # (the canary loses it whenever the core does).
  target_compile_options(fcp_bounds_canary PRIVATE $<TARGET_PROPERTY:fcp_core,COMPILE_OPTIONS>)
  add_test(NAME canary_bounds_safety
    COMMAND sh -c "\"$0\"; rc=$?; [ \"$rc\" -eq 133 ] || { echo \"expected a -fbounds-safety trap (exit 133), got $rc\"; exit 1; }"
            $<TARGET_FILE:fcp_bounds_canary>)
endif()
