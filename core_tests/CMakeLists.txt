# Plain-C17 driver for the core's tests. It is the only test runner in the MSan and
# -fbounds-safety builds, so it must stay free of C++.
add_executable(fcp_core_tests driver.c test_status.c)
target_link_libraries(fcp_core_tests PRIVATE fcp_core)
target_compile_options(fcp_core_tests PRIVATE ${FCP_WARNINGS} -Wstrict-prototypes)
add_test(NAME core_tests COMMAND fcp_core_tests)
