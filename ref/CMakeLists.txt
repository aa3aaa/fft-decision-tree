# The double-double reference DFT and the accuracy inputs (docs/prereg.md §4). It is test and
# harness code, not part of the trusted core, but the accuracy verdicts depend on it, so it is
# frozen with the rest at model-v1.
add_library(fcp_ref STATIC reference.cpp)
target_include_directories(fcp_ref PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# Error-free transformations break if a*b+c is contracted into an fma, so contraction is off
# and IEEE semantics are pinned whatever the build type adds.
target_compile_options(fcp_ref PRIVATE ${FCP_WARNINGS} -ffp-contract=off -fno-fast-math)
# Optimised in every build type, Debug included: the naive O(n^2) double-double DFT is the
# accuracy tests' reference for every 7-smooth n <= 4096, which -O0 makes too slow for ctest's
# timeout. Target options come after CMAKE_CXX_FLAGS_<CONFIG>, so this -O2 wins.
target_compile_options(fcp_ref PRIVATE -O2)
