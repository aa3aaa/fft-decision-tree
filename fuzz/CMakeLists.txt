# libFuzzer targets. Each target is named fuzz_<name>; tools/run_fuzzers.sh runs every one, with
# fuzz/corpus/<name>/ as its seed corpus when that directory exists.
function(fcp_add_fuzzer name)
  add_executable(fuzz_${name} ${ARGN})
  target_link_libraries(fuzz_${name} PRIVATE fcp_core ${FCP_FUZZ_LINK})
  target_compile_options(fuzz_${name} PRIVATE ${FCP_WARNINGS})
endfunction()

fcp_add_fuzzer(smoke smoke.c)

# Planted bugs, the null controls. tools/run_fuzzers.sh requires fuzz_canary to die with an ASan
# heap-buffer-overflow report and fuzz_canary_ubsan with a UBSan signed-overflow report, and fails
# if either target is missing. It also checks that the core archive itself is instrumented.
fcp_add_fuzzer(canary canary.c)
fcp_add_fuzzer(canary_ubsan canary_ubsan.c)
