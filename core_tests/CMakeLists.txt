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

# The access monitor (access_monitor.c): the core a second time, with a call before each load and
# store. At -O0, because an optimiser merges and drops accesses. The target links without
# -fsanitize=thread, so ThreadSanitizer's runtime is not there and the calls reach access_monitor.c.
# tsan-instrument-read-before-write: without it, a load that the same block's store follows gets no
# call (r[k] += x).
if(NOT (FCP_SANITIZE OR FCP_MSAN OR FCP_FUZZ OR FCP_BOUNDS_SAFETY))
  get_target_property(_srcs fcp_core SOURCES)
  list(TRANSFORM _srcs PREPEND ${PROJECT_SOURCE_DIR}/core/)
  add_library(fcp_core_traced OBJECT ${_srcs})
  target_include_directories(fcp_core_traced PRIVATE ${PROJECT_SOURCE_DIR}/include)
  # The codelets' frames are large at -O0, and their loop hint has no effect there.
  target_compile_options(fcp_core_traced PRIVATE $<TARGET_PROPERTY:fcp_core,COMPILE_OPTIONS>
    -O0 -fsanitize=thread "SHELL:-mllvm -tsan-instrument-read-before-write=1"
    -Wno-frame-larger-than -Wno-pass-failed)
  add_executable(access_monitor access_monitor.c $<TARGET_OBJECTS:fcp_core_traced>)
  target_include_directories(access_monitor PRIVATE ${PROJECT_SOURCE_DIR}/include
                                                    ${PROJECT_SOURCE_DIR}/core)
  target_compile_options(access_monitor PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes)
  add_test(NAME access_monitor
    COMMAND access_monitor ${CMAKE_CURRENT_SOURCE_DIR}/golden ${FCP_CORPUS_DIR}
      ${PROJECT_SOURCE_DIR}/fuzz/corpus/load)
  set_tests_properties(access_monitor PROPERTIES FIXTURES_REQUIRED load_corpus)
  # One blob, as tools/rule_witness.py runs it.
  add_test(NAME access_monitor_one
    COMMAND access_monitor --one ${CMAKE_CURRENT_SOURCE_DIR}/golden h1-magic.blob)
  set_tests_properties(access_monitor_one PROPERTIES PASS_REGULAR_EXPRESSION "^FCP_E_H1_HEADER, not run\n$")

  # One plan run by several threads at once (thread_test.c): the core a third time, with
  # ThreadSanitizer and its runtime. The control must be reported from inside the core.
  add_library(fcp_core_tsan OBJECT ${_srcs})
  target_include_directories(fcp_core_tsan PRIVATE ${PROJECT_SOURCE_DIR}/include)
  target_compile_options(fcp_core_tsan PRIVATE $<TARGET_PROPERTY:fcp_core,COMPILE_OPTIONS>
    -fsanitize=thread -Wno-frame-larger-than -Wno-pass-failed)
  find_package(Threads REQUIRED)
  add_executable(thread_test thread_test.c $<TARGET_OBJECTS:fcp_core_tsan>)
  target_include_directories(thread_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
  target_compile_options(thread_test PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes -fsanitize=thread)
  target_link_options(thread_test PRIVATE -fsanitize=thread)
  target_link_libraries(thread_test PRIVATE Threads::Threads)
  add_test(NAME thread_test COMMAND thread_test ${CMAKE_CURRENT_SOURCE_DIR}/golden)
  add_test(NAME thread_test_control
    COMMAND thread_test --race ${CMAKE_CURRENT_SOURCE_DIR}/golden)
  set_tests_properties(thread_test_control PROPERTIES
    PASS_REGULAR_EXPRESSION "ThreadSanitizer: data race[^#]*#0 (exec_|fcp_)"
    ENVIRONMENT "TSAN_OPTIONS=abort_on_error=0")
endif()

# fcp_load against a list of every element that a plan touches (field_sweep.c), in four parts. The
# plain builds run all of it, on the core a further time at -O2: a Debug core would take minutes. The
# sanitizer and -fbounds-safety builds run a sixteenth of it on their own core.
if(NOT (FCP_MSAN OR FCP_FUZZ))
  add_executable(field_sweep field_sweep.c)
  target_include_directories(field_sweep PRIVATE ${PROJECT_SOURCE_DIR}/include)
  target_compile_options(field_sweep PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes -O2)
  if(FCP_SANITIZE OR FCP_BOUNDS_SAFETY)
    target_link_libraries(field_sweep PRIVATE fcp_core)
    set(_of 64)
  else()
    add_library(fcp_core_swept OBJECT ${_srcs})
    target_include_directories(fcp_core_swept PRIVATE ${PROJECT_SOURCE_DIR}/include)
    target_compile_options(fcp_core_swept PRIVATE $<TARGET_PROPERTY:fcp_core,COMPILE_OPTIONS> -O2)
    target_sources(field_sweep PRIVATE $<TARGET_OBJECTS:fcp_core_swept>)
    set(_of 4)
    # What the sweep is for: holes in fcp_load that the other tests do not see.
    add_test(NAME field_sweep_control
      COMMAND ${Python3_EXECUTABLE} -I -B ${PROJECT_SOURCE_DIR}/tools/field_sweep_control.py
        ${PROJECT_BINARY_DIR})
  endif()
  foreach(_k RANGE 3)
    add_test(NAME field_sweep_${_k}
      COMMAND field_sweep ${CMAKE_CURRENT_SOURCE_DIR}/golden ${_k} ${_of})
  endforeach()
endif()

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
