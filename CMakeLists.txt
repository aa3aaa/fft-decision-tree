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
option(FCP_SANITIZE "AddressSanitizer + UndefinedBehaviorSanitizer on everything" OFF)
option(FCP_MSAN "MemorySanitizer on the C core and its C driver (Linux only)" OFF)
option(FCP_FUZZ "libFuzzer targets with ASan + UBSan (LLVM clang: Apple clang has no libFuzzer)" OFF)
option(FCP_BOUNDS_SAFETY "Build the C core with -fbounds-safety (Apple clang)" OFF)
option(FCP_TIDY "Run clang-tidy on the C core as part of the build" OFF)
set(FCP_CLANG_TIDY "clang-tidy" CACHE STRING "clang-tidy executable used when FCP_TIDY is ON")

include(CheckCCompilerFlag)

# ---- Option conflicts --------------------------------------------------------
if(FCP_MSAN AND (FCP_SANITIZE OR FCP_FUZZ))
  message(FATAL_ERROR "FCP_MSAN cannot be combined with FCP_SANITIZE or FCP_FUZZ")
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
if(NOT FCP_SANITIZE AND NOT FCP_FUZZ AND NOT FCP_MSAN)
  # The stack budget is a property of the production build; sanitizers inflate frames.
  list(APPEND FCP_CORE_WARNINGS -Wframe-larger-than=1024)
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
  file(GLOB _fcp_libfuzzer "/opt/homebrew/opt/llvm/lib/clang/*/lib/darwin/libclang_rt.fuzzer_osx.a")
  list(SORT _fcp_libfuzzer)
  list(POP_BACK _fcp_libfuzzer _fcp_libfuzzer_default)
  set(FCP_LIBFUZZER_ARCHIVE "${_fcp_libfuzzer_default}" CACHE FILEPATH
      "libclang_rt.fuzzer_osx.a used to link fuzz targets built with Apple clang")
  if(NOT EXISTS "${FCP_LIBFUZZER_ARCHIVE}")
    message(FATAL_ERROR "FCP_FUZZ with Apple clang needs LLVM's libFuzzer archive: "
                        "brew install llvm, or set FCP_LIBFUZZER_ARCHIVE")
  endif()
  set(FCP_SAN_COMPILE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
      -fsanitize-coverage=inline-8bit-counters,indirect-calls,trace-cmp,pc-table)
  set(FCP_SAN_LINK -fsanitize=address,undefined)
  set(FCP_FUZZ_LINK "${FCP_LIBFUZZER_ARCHIVE}" -lc++)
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

# In the core, unsigned wrap-around and lossy implicit conversions are bugs even though C defines
# them: every index computation there is meant to be checked or provably in range.
set(FCP_CORE_SAN "")
if(FCP_SANITIZE OR FCP_FUZZ)
  set(FCP_CORE_SAN -fsanitize=unsigned-integer-overflow,implicit-conversion)
endif()

if(FCP_NATIVE)
  check_c_compiler_flag(-mcpu=apple-m4 FCP_HAS_MCPU_M4)
  if(NOT FCP_HAS_MCPU_M4)
    message(FATAL_ERROR "FCP_NATIVE: this compiler does not accept -mcpu=apple-m4")
  endif()
  add_compile_options(-mcpu=apple-m4)
endif()

enable_testing()

add_subdirectory(core)
add_subdirectory(core_tests)
if(FCP_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(FCP_FUZZ)
  add_subdirectory(fuzz)
endif()
