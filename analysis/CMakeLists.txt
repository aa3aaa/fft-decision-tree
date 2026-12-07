# The analysis of docs/prereg.md sections 3 to 6, frozen at model-v1: the gate of section 5
# (docs/gate.md) and the outcomes of section 6 (docs/outcomes.md). analysis/bootstrap.py is the
# separate stdlib Python bootstrap that CI holds fcp_gate to.
add_library(fcp_analysis STATIC table.cpp gate.cpp outcomes.cpp)
target_include_directories(fcp_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fcp_analysis PUBLIC fcp_ref)
# The means are plain sums in a fixed order, so that Python gets the same doubles: no contraction.
target_compile_options(fcp_analysis PRIVATE ${FCP_WARNINGS} -ffp-contract=off -fno-fast-math)

add_executable(fcp_gate gate_main.cpp)
target_link_libraries(fcp_gate PRIVATE fcp_analysis)
target_compile_options(fcp_gate PRIVATE ${FCP_WARNINGS})

add_executable(fcp_outcomes outcomes_main.cpp)
target_link_libraries(fcp_outcomes PRIVATE fcp_analysis)
target_compile_options(fcp_outcomes PRIVATE ${FCP_WARNINGS})
