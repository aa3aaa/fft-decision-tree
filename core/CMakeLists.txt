# The trusted core: freestanding C17. No heap, no globals, no recursion, no libm.
# tools/check_freestanding.sh checks the built archive; tools/check_core_rules.sh checks the source.
add_library(fcp_core STATIC status.c)
add_library(fcp::core ALIAS fcp_core)
target_include_directories(fcp_core PUBLIC ${PROJECT_SOURCE_DIR}/include)

# -nostdlibinc leaves only the compiler's own (freestanding) headers reachable. core_config.h is
# force-included, so its #error guards and #pragma poison list come before any line of a core
# file. -fno-fast-math undoes fast-math sub-flags (-ffinite-math-only, -fassociative-math, ...)
# that might arrive through CMAKE_C_FLAGS.
set(FCP_CORE_FLAGS
  -ffreestanding -nostdlibinc -fno-common -fno-fast-math -ffp-contract=off
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/core_config.h")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  # Without hardware FMA, __builtin_fma lowers to a call to libm's fma, which the core may not
  # make. arm64 always has FMA.
  list(APPEND FCP_CORE_FLAGS -mfma)
endif()
target_compile_options(fcp_core PRIVATE
  ${FCP_WARNINGS} ${FCP_CORE_WARNINGS} ${FCP_CORE_SAN} ${FCP_CORE_FLAGS})

if(FCP_BOUNDS_SAFETY)
  check_c_compiler_flag(-fbounds-safety FCP_HAS_BOUNDS_SAFETY)
  if(NOT FCP_HAS_BOUNDS_SAFETY)
    message(FATAL_ERROR "FCP_BOUNDS_SAFETY: this compiler does not accept -fbounds-safety")
  endif()
  target_compile_options(fcp_core PRIVATE -fbounds-safety)
endif()

if(FCP_TIDY)
  find_program(FCP_CLANG_TIDY_EXE NAMES ${FCP_CLANG_TIDY} REQUIRED NO_CACHE)
  message(STATUS "clang-tidy: ${FCP_CLANG_TIDY_EXE}")
  set(_fcp_tidy ${FCP_CLANG_TIDY_EXE} ${FCP_CLANG_TIDY_ARGS} --warnings-as-errors=*)
  set_target_properties(fcp_core PROPERTIES C_CLANG_TIDY "${_fcp_tidy}")

  # misc-no-recursion builds its call graph from one translation unit, so a cycle that crosses
  # two core files is invisible to the per-file run above. Run it once more on a single TU that
  # includes every core source. Calls through function pointers are still not followed; the
  # executor dispatches with a switch, so it has none.
  get_target_property(_fcp_core_srcs fcp_core SOURCES)
  set(_fcp_core_all "")
  foreach(_s IN LISTS _fcp_core_srcs)
    string(APPEND _fcp_core_all "#include \"${CMAKE_CURRENT_SOURCE_DIR}/${_s}\"\n")
  endforeach()
  file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fcp_core_all.c CONTENT "${_fcp_core_all}")
  add_library(fcp_core_no_recursion OBJECT ${CMAKE_CURRENT_BINARY_DIR}/fcp_core_all.c)
  target_include_directories(fcp_core_no_recursion PRIVATE ${PROJECT_SOURCE_DIR}/include
                                                           ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(fcp_core_no_recursion PRIVATE ${FCP_CORE_FLAGS})
  set_target_properties(fcp_core_no_recursion PROPERTIES C_CLANG_TIDY
    "${_fcp_tidy};--checks=-*,misc-no-recursion;--header-filter=.*/core/.*")
endif()
