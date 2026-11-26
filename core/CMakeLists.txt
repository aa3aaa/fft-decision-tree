# The trusted core: freestanding C17. No heap, no globals, no recursion, no libm.
# tools/check_freestanding.sh checks the built archive; tools/check_core_rules.sh checks the source.
add_library(fcp_core STATIC status.c)
add_library(fcp::core ALIAS fcp_core)
target_include_directories(fcp_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_compile_options(fcp_core PRIVATE
  ${FCP_WARNINGS} ${FCP_CORE_WARNINGS} ${FCP_CORE_SAN}
  -ffreestanding -fno-common -ffp-contract=off)

if(FCP_BOUNDS_SAFETY)
  check_c_compiler_flag(-fbounds-safety FCP_HAS_BOUNDS_SAFETY)
  if(NOT FCP_HAS_BOUNDS_SAFETY)
    message(FATAL_ERROR "FCP_BOUNDS_SAFETY: this compiler does not accept -fbounds-safety")
  endif()
  target_compile_options(fcp_core PRIVATE -fbounds-safety)
endif()

if(FCP_TIDY)
  find_program(FCP_CLANG_TIDY_EXE NAMES ${FCP_CLANG_TIDY} REQUIRED)
  set_target_properties(fcp_core PROPERTIES C_CLANG_TIDY "${FCP_CLANG_TIDY_EXE};--warnings-as-errors=*")
endif()
