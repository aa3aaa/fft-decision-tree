# libFuzzer targets. Each target is named fuzz_<name>; tools/run_fuzzers.sh runs every one, with
# fuzz/corpus/<name>/ as its seed corpus when that directory exists.
function(fcp_add_fuzzer name)
  add_executable(fuzz_${name} ${ARGN})
  target_link_libraries(fuzz_${name} PRIVATE fcp_core ${FCP_FUZZ_LINK})
  target_compile_options(fuzz_${name} PRIVATE ${FCP_WARNINGS})
endfunction()

fcp_add_fuzzer(smoke smoke.c)

# A planted heap overflow. tools/run_fuzzers.sh requires this target to crash with an ASan report;
# if it ever runs clean, the fuzz build has silently lost its sanitizer.
fcp_add_fuzzer(canary canary.c)
