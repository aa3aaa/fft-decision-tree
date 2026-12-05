# The trusted core: freestanding C17. No heap, no globals, no recursion, no libm.
# tools/check_freestanding.sh checks the built archive; tools/check_core_rules.sh checks the source.
add_library(fcp_core STATIC status.c load.c exec.c codelets/codelets.c)
if(FCP_SANITIZE OR FCP_FUZZ)
  # Sanitizer builds only, never release: one planted bug per UBSan group the core depends on,
  # compiled with the core's own flags, so core_tests/ and fuzz/ can prove each group reached the
  # core and not only the test binaries (core/san_probe.h).
  target_sources(fcp_core PRIVATE san_probe.c)
endif()
add_library(fcp::core ALIAS fcp_core)
target_include_directories(fcp_core PUBLIC ${PROJECT_SOURCE_DIR}/include)

# -nostdlibinc leaves only the compiler's own (freestanding) headers reachable. core_config.h is
# force-included, so its #error guards and #pragma poison list come before any line of a core
# file. Target options come after CMAKE_C_FLAGS on the command line, so -fno-fast-math resets any
# fast-math sub-flag (-ffinite-math-only, -fassociative-math, -fno-honor-nans, -ffp-model=fast,
# ...) given there; fcp_check_core_target below refuses per-source flags, the one thing that
# would come after these.
# -fno-strict-aliasing: the executor reads COMPLEX and INDEX_U32 table data in place from the
# arena's byte copy of the blob, as double and uint32_t (docs/format.md section 2 aligns them).
# -fno-math-errno: the core has no errno, and with it __builtin_sqrt is one instruction everywhere
# (Linux targets default to -fmath-errno, which keeps a libm call). -fdenormal-fp-math=ieee undoes
# a flush-to-zero mode that -fno-fast-math leaves alone.
# -fstrict-flex-arrays=3: without it, clang takes an array at the end of a struct (the plan's 64
# tables, a slot's strides) for a flexible one, and -fsanitize=bounds does not check its index.
set(FCP_CORE_FLAGS
  -ffreestanding -nostdlibinc -fno-common -fno-fast-math -fno-math-errno -fdenormal-fp-math=ieee
  -ffp-contract=off -fno-strict-aliasing -fstrict-flex-arrays=3
  "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/core_config.h\"")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  # Without hardware FMA, __builtin_fma lowers to a call to libm's fma, which the core may not
  # make. arm64 always has FMA. core_config.h refuses an x86-64 core built without it (an x86_64
  # slice of a universal macOS build, for instance).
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
  # The list is read at generate time, so sources added later (target_sources, a subdirectory, a
  # generator) are included too; relative names resolve through -I core/. Two core files may not
  # define the same file-local (static) name, since they share this TU: prefix statics with the
  # file's own name.
  file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fcp_core_all.c CONTENT
    "#include \"$<JOIN:$<FILTER:$<TARGET_PROPERTY:fcp_core,SOURCES>,INCLUDE,\\.c$>,\"\n#include \">\"\n")
  set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/fcp_core_all.c PROPERTIES GENERATED TRUE)
  add_library(fcp_core_no_recursion OBJECT ${CMAKE_CURRENT_BINARY_DIR}/fcp_core_all.c)
  target_include_directories(fcp_core_no_recursion PRIVATE ${PROJECT_SOURCE_DIR}/include
                                                           ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(fcp_core_no_recursion PRIVATE ${FCP_CORE_FLAGS})
  set_target_properties(fcp_core_no_recursion PROPERTIES C_CLANG_TIDY
    "${_fcp_tidy};--checks=-*,misc-no-recursion;--header-filter=.*/core/.*")
  add_dependencies(fcp_core_no_recursion fcp_core)
endif()

# Configure-time guards, run once the whole project has been read (sources and properties can be
# added from anywhere until then). Each closes a way for one core file to escape what the checks
# and canaries see for the target as a whole:
#   - per-source flags would come after the core flags (stripping a sanitizer, -fbounds-safety or
#     the FP flags from one file while san_probe.c and the bounds canary keep them);
#   - every source must be a file under core/, so tools/check_core_rules.sh scans it (no generated
#     sources and no $<TARGET_OBJECTS:...> from another library, whose code the cross-file
#     no-recursion TU would miss);
#   - basenames must be unique: ar stores members by basename, and two members with one name are
#     indistinguishable to nm (tools/check_instrumented.sh refuses such archives too);
#   - fcp_core links no other library.
function(fcp_check_core_target)
  get_target_property(_srcs fcp_core SOURCES)
  get_target_property(_dir fcp_core SOURCE_DIR)
  set(_names "")
  foreach(_s IN LISTS _srcs)
    if(_s MATCHES "[$]<")
      message(FATAL_ERROR "fcp_core: source ${_s} is a generator expression; core sources must be files under core/")
    endif()
    cmake_path(ABSOLUTE_PATH _s BASE_DIRECTORY "${_dir}" NORMALIZE OUTPUT_VARIABLE _abs)
    cmake_path(IS_PREFIX _dir "${_abs}" NORMALIZE _inside)
    if(NOT _inside OR NOT EXISTS "${_abs}")
      message(FATAL_ERROR "fcp_core: source ${_s} is not a file under core/")
    endif()
    foreach(_p COMPILE_OPTIONS COMPILE_FLAGS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES)
      get_source_file_property(_v "${_abs}" TARGET_DIRECTORY fcp_core ${_p})
      if(_v)
        message(FATAL_ERROR "fcp_core: ${_s} has the source property ${_p}=${_v}; core files take the target's flags only")
      endif()
    endforeach()
    cmake_path(GET _abs FILENAME _name)
    if(_name IN_LIST _names)
      message(FATAL_ERROR "fcp_core: two sources are named ${_name}; archive members are stored by basename")
    endif()
    list(APPEND _names "${_name}")
  endforeach()
  foreach(_p LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_v fcp_core ${_p})
    if(_v)
      message(FATAL_ERROR "fcp_core: ${_p}=${_v}; the core links nothing")
    endif()
  endforeach()
endfunction()
cmake_language(DEFER DIRECTORY ${PROJECT_SOURCE_DIR} CALL fcp_check_core_target)
