# The planner: untrusted C++20. It builds plan blobs; the core verifies every one it is given.
# One source per line, so each M2 PR touches only its own line (or none).
add_library(fcp_planner STATIC
  serialize.cpp
  builder.cpp
  passes.cpp
  twiddle.cpp
  stockham.cpp
  numtheory.cpp
  kernel_fft.cpp
  direct.cpp
  tree.cpp
  validate.cpp
  goodthomas.cpp
  rader.cpp
  bluestein.cpp
  compose_size.cpp
  compose.cpp
  counts.cpp
  candidates.cpp
  b1prime.cpp
  report_costs.cpp
  b1.cpp
  b0.cpp
  baselines.cpp
)
add_library(fcp::planner ALIAS fcp_planner)
target_include_directories(fcp_planner PUBLIC ${PROJECT_SOURCE_DIR}/include
                                       PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fcp_planner PRIVATE ${FCP_WARNINGS})
