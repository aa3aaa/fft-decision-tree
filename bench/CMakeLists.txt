# The benchmark harness (docs/plan.md §4, docs/prereg.md §3). macOS only: its counters and checks
# come from Mach, libproc and IOKit. It is frozen at model-v1 with the rest.

add_library(fcp_bench STATIC sysprobe.cpp)
target_include_directories(fcp_bench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fcp_bench PRIVATE ${FCP_WARNINGS})
target_link_libraries(fcp_bench PUBLIC "-framework CoreFoundation" "-framework IOKit")

add_executable(fcp_preflight preflight_main.cpp)
target_link_libraries(fcp_preflight PRIVATE fcp_bench)
target_compile_options(fcp_preflight PRIVATE ${FCP_WARNINGS})
