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
  features.cpp
  node_ops.cpp
  b2.cpp
  b3m.cpp
  b4.cpp
  piece_plans.cpp
  explain.cpp
  natural.cpp
  plan_space.cpp
  top_plans.cpp
  random_plans.cpp
  neighbours.cpp
  sample.cpp
  b2_top.cpp
  audit.cpp
)
add_library(fcp::planner ALIAS fcp_planner)
target_include_directories(fcp_planner PUBLIC ${PROJECT_SOURCE_DIR}/include
                                       PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fcp_planner PRIVATE ${FCP_WARNINGS})

# fcp_explain (docs/planners/b2.md section 6): B2's prediction for one plan, split up. It reads the
# pre-registered lengths to refuse a test length (docs/prereg.md section 2).
add_executable(fcp_explain explain_main.cpp)
target_link_libraries(fcp_explain PRIVATE fcp_planner)
target_include_directories(fcp_explain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(fcp_explain
  PRIVATE FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
target_compile_options(fcp_explain PRIVATE ${FCP_WARNINGS})

# fcp_audit (planner/audit.hpp): the audit sample of docs/prereg.md section 6 for a split of the
# pre-registered lengths, or for non-test lengths named on their own. Untimed.
add_executable(fcp_audit audit_main.cpp)
target_link_libraries(fcp_audit PRIVATE fcp_planner fcp_ref)
target_include_directories(fcp_audit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(fcp_audit
  PRIVATE FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
target_compile_options(fcp_audit PRIVATE ${FCP_WARNINGS})

# fcp_sample (planner/sample.hpp, docs/planners/sample.md): Stage B's sample from fcp_top16's list,
# each seed's plan list and their union. Untimed and model-free; train lengths only.
add_executable(fcp_sample sample_main.cpp)
target_link_libraries(fcp_sample PRIVATE fcp_planner fcp_ref)
target_include_directories(fcp_sample PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(fcp_sample
  PRIVATE FCP_LENGTHS_TSV="${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv")
target_compile_options(fcp_sample PRIVATE ${FCP_WARNINGS})
