# The load-and-execute target as a plain program that runs it on files (replay.c), in the builds that
# have no libFuzzer. The seed corpus and the golden blobs: they hold at least this many plans that the
# target runs.
if(NOT FCP_FUZZ)
  add_executable(fuzz_replay replay.c load.c)
  target_link_libraries(fuzz_replay PRIVATE fcp_core)
  target_compile_options(fuzz_replay PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes)
  add_test(NAME fuzz_replay COMMAND fuzz_replay 270
    ${CMAKE_CURRENT_SOURCE_DIR}/corpus/load ${PROJECT_SOURCE_DIR}/core_tests/golden)
  return()
endif()

# libFuzzer targets. Each target is named fuzz_<name>; tools/run_fuzzers.sh runs every one, with
# fuzz/corpus/<name>/ as its seed corpus when that directory exists.
function(fcp_add_fuzzer name)
  add_executable(fuzz_${name} ${ARGN})
  target_link_libraries(fuzz_${name} PRIVATE fcp_core ${FCP_FUZZ_LINK})
  target_compile_options(fuzz_${name} PRIVATE ${FCP_WARNINGS})
endfunction()

# fcp_load and fcp_execute on arbitrary blobs, with the two-fill monitor (load.c) and the mutator that
# knows the format (mutate.c). Its seeds in fuzz/corpus/load/ come from tools/load_corpus.py --seeds-dir.
fcp_add_fuzzer(load load.c mutate.c)

# Planted bugs, the null controls. tools/run_fuzzers.sh requires fuzz_canary to die with an ASan
# heap-buffer-overflow report, fuzz_canary_ubsan with a UBSan signed-overflow report and each
# fuzz_canary_core_<probe> with its own report from inside the core, and fails if any is missing.
# It also checks that every core member references the ASan runtime and, if it has code of its
# own, the coverage hook.
fcp_add_fuzzer(canary canary.c)
fcp_add_fuzzer(canary_ubsan canary_ubsan.c)
# The core's planted bugs (core/san_probe.c, sanitizer and fuzz builds only), one target per UBSan
# group: each proves that group reached the core itself.
set(_fcp_probe 1)
foreach(_name add inc narrow shl1)
  fcp_add_fuzzer(canary_core_${_name} canary_core.c)
  target_include_directories(fuzz_canary_core_${_name} PRIVATE ${PROJECT_SOURCE_DIR}/core)
  target_compile_definitions(fuzz_canary_core_${_name} PRIVATE FCP_PROBE=${_fcp_probe})
  math(EXPR _fcp_probe "${_fcp_probe} + 1")
endforeach()
