cmake_minimum_required(VERSION 3.25)
project(fcp VERSION 0.0.0 LANGUAGES C CXX)

# The warning set, the sanitizers and -fbounds-safety are all clang's.
if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "fcp builds with clang only (Apple clang or LLVM clang)")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(FCP_BUILD_TESTS "Build the GoogleTest suite (downloads GoogleTest)" ON)
option(FCP_WERROR "Treat warnings as errors" ON)
option(FCP_NATIVE "Tune for the Apple M4 (-mcpu=apple-m4); headline benchmarks use this" OFF)
option(FCP_BUILD_2 "Build 2 of fcp_slot: its objects linked in reverse, functions aligned to 64 bytes" OFF)
option(FCP_SANITIZE "AddressSanitizer + UndefinedBehaviorSanitizer on everything" OFF)
option(FCP_MSAN "MemorySanitizer on the C core and its C driver (Linux only)" OFF)
option(FCP_FUZZ "libFuzzer targets with ASan + UBSan (macOS: Apple clang ASan + LLVM's libFuzzer archive)" OFF)
option(FCP_BOUNDS_SAFETY "Build the C core with -fbounds-safety (Apple clang)" OFF)
option(FCP_TIDY "Run clang-tidy on the C core as part of the build" OFF)
set(FCP_CLANG_TIDY "clang-tidy" CACHE STRING "clang-tidy executable used when FCP_TIDY is ON")
set(FCP_CLANG_TIDY_ARGS "" CACHE STRING "Extra clang-tidy arguments (a ;-list), e.g. --extra-arg=-resource-dir=...")

include(CheckCCompilerFlag)

# ---- Option conflicts --------------------------------------------------------
if(FCP_MSAN AND (FCP_SANITIZE OR FCP_FUZZ))
  message(FATAL_ERROR "FCP_MSAN cannot be combined with FCP_SANITIZE or FCP_FUZZ")
endif()
if(FCP_SANITIZE AND FCP_FUZZ)
  # FCP_SANITIZE's branch below would take over and the fuzz targets would lose libFuzzer.
  message(FATAL_ERROR "FCP_SANITIZE and FCP_FUZZ are separate builds (the fuzz build has ASan + UBSan)")
endif()
if(FCP_MSAN AND APPLE)
  message(FATAL_ERROR "FCP_MSAN: MemorySanitizer is not available on macOS")
endif()
if(FCP_MSAN AND FCP_BUILD_TESTS)
  # MSan needs every linked library instrumented, including libc++, so the C++ suite stays out.
  # The plain-C17 driver in core_tests/ exists for this build.
  message(FATAL_ERROR "FCP_MSAN needs FCP_BUILD_TESTS=OFF")
endif()

# ---- Warnings ----------------------------------------------------------------
set(FCP_WARNINGS
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshorten-64-to-32 -Wshadow
    -Wcast-qual -Wvla -Wimplicit-fallthrough -Wswitch-enum)
if(FCP_WERROR)
  list(APPEND FCP_WARNINGS -Werror)
endif()

# Extra rules for the trusted core only.
set(FCP_CORE_WARNINGS -Wstrict-prototypes -Wmissing-prototypes -Wmissing-variable-declarations)
if(NOT FCP_SANITIZE AND NOT FCP_FUZZ AND NOT FCP_MSAN AND NOT FCP_BOUNDS_SAFETY)
  # The stack budget is a property of optimised builds: sanitizers and -fbounds-safety's wide
  # pointers inflate frames (the radix-16 twiddle codelets need 1568 B with bounds checks, under
  # 1 KiB without), and -O0 gives every temporary its own slot. Release and the RelWithDebInfo CI
  # builds enforce it.
  list(APPEND FCP_CORE_WARNINGS $<$<NOT:$<CONFIG:Debug>>:-Wframe-larger-than=1024>)
else()
  # The same instrumentation stops the vectoriser from honouring the codelets' loop hint
  # (tools/gen_codelets.py), and clang reports each such loop as a failed transformation. The
  # optimised builds keep that warning as an error, and tools/check_vectorised.sh checks the
  # release core's codelets.
  list(APPEND FCP_CORE_WARNINGS -Wno-pass-failed)
endif()

# ---- Sanitizers (global, so every linked object is instrumented alike) ---------
set(FCP_SAN_COMPILE "")
set(FCP_SAN_LINK "")
set(FCP_FUZZ_LINK "")
if(FCP_SANITIZE)
  set(FCP_SAN_COMPILE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  set(FCP_SAN_LINK -fsanitize=address,undefined)
elseif(FCP_FUZZ AND CMAKE_C_COMPILER_ID STREQUAL "AppleClang")
  # Apple clang has a working ASan but ships no libFuzzer, and Homebrew clang 21's ASan hangs
  # before main on macOS 26. So the Mac build uses Apple clang's ASan with the same coverage
  # instrumentation -fsanitize=fuzzer-no-link turns on, linked against LLVM's libFuzzer archive.
  # fuzz/canary.c checks on every run that this combination still reports memory errors.
  set(FCP_LLVM_PREFIX "/opt/homebrew/opt/llvm" CACHE PATH
      "LLVM prefix searched for libclang_rt.fuzzer_osx.a")
  set(FCP_LIBFUZZER_ARCHIVE "" CACHE FILEPATH
      "libclang_rt.fuzzer_osx.a for fuzz targets built with Apple clang (empty: newest under FCP_LLVM_PREFIX)")
  set(_fcp_libfuzzer_archive "${FCP_LIBFUZZER_ARCHIVE}")
  if(NOT _fcp_libfuzzer_archive)
    # Globbed on every configure, so installing or upgrading LLVM needs no cache surgery.
    file(GLOB _fcp_libfuzzer "${FCP_LLVM_PREFIX}/lib/clang/*/lib/darwin/libclang_rt.fuzzer_osx.a")
    list(SORT _fcp_libfuzzer COMPARE NATURAL ORDER DESCENDING)
    if(_fcp_libfuzzer)
      list(GET _fcp_libfuzzer 0 _fcp_libfuzzer_archive)
    endif()
    if(NOT _fcp_libfuzzer_archive)
      message(FATAL_ERROR "FCP_FUZZ with Apple clang needs LLVM's libFuzzer archive; none found under "
                          "${FCP_LLVM_PREFIX}/lib/clang/*/lib/darwin/. brew install llvm, or set "
                          "FCP_LLVM_PREFIX or FCP_LIBFUZZER_ARCHIVE")
    endif()
  elseif(NOT EXISTS "${_fcp_libfuzzer_archive}" OR IS_DIRECTORY "${_fcp_libfuzzer_archive}")
    message(FATAL_ERROR "FCP_LIBFUZZER_ARCHIVE=${_fcp_libfuzzer_archive} does not exist")
  endif()
  message(STATUS "libFuzzer archive: ${_fcp_libfuzzer_archive}")
  set(FCP_SAN_COMPILE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
      -fsanitize-coverage=inline-8bit-counters,indirect-calls,trace-cmp,pc-table)
  set(FCP_SAN_LINK -fsanitize=address,undefined)
  set(FCP_FUZZ_LINK "${_fcp_libfuzzer_archive}" -lc++)
elseif(FCP_FUZZ)
  set(FCP_SAN_COMPILE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all
                      -fno-omit-frame-pointer)
  set(FCP_SAN_LINK -fsanitize=address,undefined)
  set(FCP_FUZZ_LINK -fsanitize=fuzzer)
elseif(FCP_MSAN)
  set(FCP_SAN_COMPILE -fsanitize=memory -fsanitize-memory-track-origins=2 -fno-omit-frame-pointer)
  set(FCP_SAN_LINK -fsanitize=memory)
endif()
add_compile_options(${FCP_SAN_COMPILE})
add_link_options(${FCP_SAN_LINK})

# In the core, unsigned wrap-around (including bits shifted out of an unsigned value) and lossy
# implicit conversions are bugs even though C defines them: every index computation there is meant
# to be checked or provably in range.
set(FCP_CORE_SAN "")
if(FCP_SANITIZE OR FCP_FUZZ)
  set(FCP_CORE_SAN -fsanitize=unsigned-integer-overflow,unsigned-shift-base,implicit-conversion)
endif()

if(FCP_NATIVE)
  check_c_compiler_flag(-mcpu=apple-m4 FCP_HAS_MCPU_M4)
  if(NOT FCP_HAS_MCPU_M4)
    message(FATAL_ERROR "FCP_NATIVE: this compiler does not accept -mcpu=apple-m4")
  endif()
  add_compile_options(-mcpu=apple-m4)
endif()

# Build 2 of the headline binary (docs/prereg.md section 3, Seeds and builds). bench/CMakeLists.txt
# reverses the link; nothing else differs from build 1.
if(FCP_BUILD_2)
  if(CMAKE_VERSION VERSION_LESS 3.27)
    message(FATAL_ERROR "FCP_BUILD_2 needs CMake 3.27 or later ($<LIST:REVERSE>)")
  endif()
  add_compile_options(-falign-functions=64)
endif()

enable_testing()

add_subdirectory(core)
add_subdirectory(core_tests)
add_subdirectory(ref)
add_subdirectory(model)
add_subdirectory(analysis)
# The tidy build runs clang-tidy on the core only, and compiles with Homebrew clang, whose libc++
# <complex> does not build against the macOS 27 SDK (INFINITY undeclared, even for a bare
# #include <complex>). The planner uses <complex>, and nothing in that build needs it.
if(NOT FCP_TIDY)
  add_subdirectory(planner)
endif()
if(APPLE)
  add_subdirectory(bench)
endif()
if(FCP_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(NOT FCP_TIDY)
  add_subdirectory(fuzz)
endif()
