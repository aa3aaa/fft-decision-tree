# The fits (docs/fit.md): NNLS, ridge, cross-validation and VIF merges. Plain C++20 with no
# dependency but ref/'s SplitMix64; frozen at model-v1 with the rest (docs/prereg.md section 2).
add_library(fcp_model STATIC
  linalg.cpp
  fit.cpp
)
target_include_directories(fcp_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fcp_model PUBLIC fcp_ref)
target_compile_options(fcp_model PRIVATE ${FCP_WARNINGS})
