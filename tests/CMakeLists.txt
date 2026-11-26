include(FetchContent)
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
  URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

add_executable(fcp_tests abi_test.cpp ref_test.cpp codelet_test.cpp)
target_link_libraries(fcp_tests PRIVATE fcp_core fcp_ref GTest::gtest_main)
# The generated codelets' internal interface (core/codelets/codelets.h).
target_include_directories(fcp_tests PRIVATE ${PROJECT_SOURCE_DIR}/core/codelets)
target_compile_options(fcp_tests PRIVATE ${FCP_WARNINGS})
gtest_discover_tests(fcp_tests DISCOVERY_MODE PRE_TEST)
