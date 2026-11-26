# The planner: untrusted C++20. It builds plan blobs; the core verifies every one it is given.
add_library(fcp_planner STATIC serialize.cpp builder.cpp twiddle.cpp stockham.cpp)
add_library(fcp::planner ALIAS fcp_planner)
target_include_directories(fcp_planner PUBLIC ${PROJECT_SOURCE_DIR}/include
                                       PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fcp_planner PRIVATE ${FCP_WARNINGS})
