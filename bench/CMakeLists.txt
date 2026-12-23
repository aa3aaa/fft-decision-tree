# The benchmark harness (docs/plan.md §4, docs/prereg.md §3). macOS only: its counters and checks
# come from Mach, libproc and IOKit. It is frozen at model-v1 with the rest.

# The pre-registered length table, compiled in. The build stops if the file is not the one
# docs/prereg.md states (tools/gen_lengths.py --check ties the two together in CI).
set(FCP_LENGTHS_FILE ${PROJECT_SOURCE_DIR}/results/prereg/lengths.tsv)
set(FCP_LENGTHS_SHA256_EXPECTED 0e59170134deb2c12654d35cb18490f7be23629dfbde216e5bb08552694e81c3)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${FCP_LENGTHS_FILE})
file(SHA256 ${FCP_LENGTHS_FILE} FCP_LENGTHS_SHA256)
if(NOT FCP_LENGTHS_SHA256 STREQUAL FCP_LENGTHS_SHA256_EXPECTED)
  message(FATAL_ERROR "results/prereg/lengths.tsv has SHA-256 ${FCP_LENGTHS_SHA256}, "
                      "not the pre-registered ${FCP_LENGTHS_SHA256_EXPECTED}")
endif()
file(READ ${FCP_LENGTHS_FILE} FCP_LENGTHS_TSV)
configure_file(lengths.inc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/lengths.inc @ONLY)

add_library(fcp_bench STATIC sysprobe.cpp power.cpp lengths.cpp harness.cpp plan_instance.cpp
                             aa_config.cpp digest.cpp quiet.cpp)
target_include_directories(fcp_bench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
                                     PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(fcp_bench PRIVATE FCP_LENGTHS_SHA256="${FCP_LENGTHS_SHA256}")
target_compile_options(fcp_bench PRIVATE ${FCP_WARNINGS})
target_link_libraries(fcp_bench PUBLIC fcp_ref fcp_core "-framework CoreFoundation" "-framework IOKit")

# fcp_clockdiag's logic and runners, behind an injected environment so its tests time nothing.
add_library(fcp_clockdiag_lib STATIC clockdiag.cpp)
target_link_libraries(fcp_clockdiag_lib PUBLIC fcp_bench)
target_compile_options(fcp_clockdiag_lib PRIVATE ${FCP_WARNINGS})

# fcp_clockdiag2's logic and driver (docs/clock-diag-2.md), behind injected hooks so its tests
# time nothing.
add_library(fcp_clockdiag2_lib STATIC clockdiag2.cpp)
target_link_libraries(fcp_clockdiag2_lib PUBLIC fcp_clockdiag_lib fcp_bench)
target_compile_options(fcp_clockdiag2_lib PRIVATE ${FCP_WARNINGS})

add_executable(fcp_preflight preflight_main.cpp)
target_link_libraries(fcp_preflight PRIVATE fcp_bench)
target_compile_options(fcp_preflight PRIVATE ${FCP_WARNINGS})

# The vDSP wrapper (docs/vdsp.md): Accelerate's DFT and FFT entry points as harness instances, the
# reference column. Its own library, so only what uses it links Accelerate.
add_library(fcp_vdsp_lib STATIC vdsp.cpp)
target_link_libraries(fcp_vdsp_lib PUBLIC fcp_bench "-framework Accelerate")
target_compile_options(fcp_vdsp_lib PRIVATE ${FCP_WARNINGS})

# The A/A check on train lengths (M1). It needs the planner, which the tidy build leaves out.
if(TARGET fcp_planner)
  add_executable(fcp_aa aa_main.cpp)
  target_link_libraries(fcp_aa PRIVATE fcp_bench fcp_planner)
  target_compile_options(fcp_aa PRIVATE ${FCP_WARNINGS})

  # The clock diagnostic: one unscored session on train lengths (bench/clockdiag.hpp).
  add_executable(fcp_clockdiag clockdiag_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_clockdiag PRIVATE fcp_clockdiag_lib fcp_bench fcp_planner)
  target_compile_options(fcp_clockdiag PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_clockdiag PRIVATE
    FCP_CLOCKDIAG_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
    FCP_CLOCKDIAG_NATIVE=$<BOOL:${FCP_NATIVE}>)

  # clock-diag-2: fcp_aa's procedure under a battery condition, unscored (docs/clock-diag-2.md).
  add_executable(fcp_clockdiag2 clockdiag2_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_clockdiag2 PRIVATE fcp_clockdiag2_lib fcp_clockdiag_lib fcp_bench
                                               fcp_planner)
  target_compile_options(fcp_clockdiag2 PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_clockdiag2 PRIVATE
    FCP_CLOCKDIAG2_BUILD_TYPE="$<CONFIG>"
    FCP_CLOCKDIAG2_NATIVE=$<BOOL:${FCP_NATIVE}>)

  # The context test of M2 (docs/context-test.md): a codelet at its in-parent strides against unit
  # strides, on train-length parents only. Its logic and driver are behind injected hooks, so its
  # tests time nothing. No test runs the executable.
  add_library(fcp_context_lib STATIC context.cpp)
  target_link_libraries(fcp_context_lib PUBLIC fcp_clockdiag2_lib fcp_clockdiag_lib fcp_bench
                                               fcp_planner)
  target_compile_options(fcp_context_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_context context_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_context PRIVATE fcp_context_lib)
  target_compile_options(fcp_context PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_context PRIVATE
    FCP_CONTEXT_BUILD_TYPE="$<CONFIG>"
    FCP_CONTEXT_NATIVE=$<BOOL:${FCP_NATIVE}>)

  # Stage A of the cost model (docs/stage-a.md): the microbenchmarks, on kernels and on plans of
  # train or unlisted lengths only. Its grid, plans and driver are behind injected hooks, so its
  # tests time nothing. No test runs the executable.
  add_library(fcp_micro_lib STATIC micro.cpp micro_loops.cpp)
  target_link_libraries(fcp_micro_lib PUBLIC fcp_clockdiag2_lib fcp_clockdiag_lib fcp_bench
                                             fcp_planner)
  # planner/builder.hpp, the plan builder, which the planner keeps private.
  target_include_directories(fcp_micro_lib PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_micro_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_micro micro_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_micro PRIVATE fcp_micro_lib)
  target_compile_options(fcp_micro PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_micro PRIVATE
    FCP_MICRO_BUILD_TYPE="$<CONFIG>"
    FCP_MICRO_NATIVE=$<BOOL:${FCP_NATIVE}>)

  # Stage B of the cost model (docs/stage-b.md): whole plans from a list, on train lengths only.
  # Its driver follows fcp_micro's, behind injected hooks, so its tests time nothing. No test runs
  # the executable.
  add_library(fcp_stageb_lib STATIC stageb.cpp)
  target_link_libraries(fcp_stageb_lib PUBLIC fcp_micro_lib fcp_planner fcp_vdsp_lib)
  target_include_directories(fcp_stageb_lib PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_stageb_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_stageb stageb_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_stageb PRIVATE fcp_stageb_lib)
  target_compile_options(fcp_stageb PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_stageb PRIVATE
    FCP_STAGEB_BUILD_TYPE="$<CONFIG>"
    FCP_STAGEB_NATIVE=$<BOOL:${FCP_NATIVE}>)

  # The core once more, to time what -fbounds-safety costs (bounds.hpp): fcp_core's own sources and
  # flags with -fbounds-safety after them, and each of its functions renamed, so that both link into
  # fcp_stageb. The two warnings are off for the reasons CMakeLists.txt gives. The builds whose
  # fcp_core is itself instrumented have nothing to compare, and there fcp_stageb refuses the lines
  # that ask for it.
  check_c_compiler_flag(-fbounds-safety FCP_HAS_BOUNDS_SAFETY)
  if(FCP_HAS_BOUNDS_SAFETY AND NOT (FCP_SANITIZE OR FCP_FUZZ OR FCP_MSAN OR FCP_BOUNDS_SAFETY))
    get_target_property(_core_srcs fcp_core SOURCES)
    get_target_property(_core_dir fcp_core SOURCE_DIR)
    list(TRANSFORM _core_srcs PREPEND "${_core_dir}/")
    add_library(fcp_core_checked STATIC ${_core_srcs})
    target_include_directories(fcp_core_checked PRIVATE ${PROJECT_SOURCE_DIR}/include)
    target_compile_options(fcp_core_checked PRIVATE $<TARGET_PROPERTY:fcp_core,COMPILE_OPTIONS>
      -fbounds-safety -Wno-pass-failed -Wno-frame-larger-than)
    foreach(_f abi_version arena_size codelet_run execute load plan_flags plan_n plan_work
               plan_work_elems status_name)
      target_compile_definitions(fcp_core_checked PRIVATE fcp_${_f}=fcp_checked_${_f})
    endforeach()
    add_library(fcp_bounds_lib STATIC bounds.cpp)
    target_link_libraries(fcp_bounds_lib PUBLIC fcp_bench PRIVATE fcp_core_checked)
    target_compile_options(fcp_bounds_lib PRIVATE ${FCP_WARNINGS})
    target_link_libraries(fcp_stageb PRIVATE fcp_bounds_lib)
    target_compile_definitions(fcp_stageb PRIVATE FCP_STAGEB_BOUNDS=1)
  endif()

  # The Stage A prior (docs/fit.md section 2): B2's coefficients fitted to Stage A's plan cases,
  # from a run's cases.tsv. It times nothing: the features come from the plans, the times from
  # the file.
  add_library(fcp_prior_lib STATIC prior.cpp bends.cpp)
  target_link_libraries(fcp_prior_lib PUBLIC fcp_micro_lib fcp_model fcp_planner)
  target_include_directories(fcp_prior_lib PUBLIC ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_prior_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_prior prior_main.cpp)
  target_link_libraries(fcp_prior PRIVATE fcp_prior_lib)
  target_compile_options(fcp_prior PRIVATE ${FCP_WARNINGS})

  # Stage B's top 16 plans of each train length (docs/fit.md section 4) from a θ file. It times
  # nothing: two searches over the plan space, by B1''s op count and by B2's prediction.
  add_executable(fcp_top16 top16_main.cpp)
  target_link_libraries(fcp_top16 PRIVATE fcp_bench fcp_model fcp_planner)
  target_include_directories(fcp_top16 PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_top16 PRIVATE ${FCP_WARNINGS})

  # The fits of B2 and B1'-fit (docs/stage-b.md section 5) from Stage B's cells.tsv, a seed's
  # plans and the Stage A prior. It times nothing: the features come from the plans.
  add_library(fcp_fits_lib STATIC fits.cpp)
  target_link_libraries(fcp_fits_lib PUBLIC fcp_stageb_lib fcp_model fcp_planner)
  target_include_directories(fcp_fits_lib PUBLIC ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_fits_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_fit fits_main.cpp)
  target_link_libraries(fcp_fit PRIVATE fcp_fits_lib)
  target_compile_options(fcp_fit PRIVATE ${FCP_WARNINGS})

  # The slot runner (docs/slot.md): one attempt at S1-S3, E1-E3 or T1-T3 from a plan list, or one
  # part of E0 or T0 (B3m and B4 through the in-context timer, section 9), in rehearsal mode on
  # train lengths so far. Its driver follows fcp_stageb's, behind injected hooks, so its tests time
  # nothing. No test runs the executable. Section 4's check of a part's plans is
  # tests/plan_accuracy.hpp's, as fcp_accuracy runs it.
  add_library(fcp_slot_lib STATIC slot.cpp slot_list.cpp part.cpp accuracy_file.cpp)
  target_link_libraries(fcp_slot_lib PUBLIC fcp_micro_lib fcp_planner fcp_vdsp_lib
                                            fcp_in_context_lib)
  target_include_directories(fcp_slot_lib PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_slot_lib PRIVATE ${FCP_WARNINGS})
  add_library(fcp_slot_main OBJECT slot_main.cpp clockdiag_sys.cpp)
  target_link_libraries(fcp_slot_main PRIVATE fcp_slot_lib)
  target_include_directories(fcp_slot_main PRIVATE ${PROJECT_SOURCE_DIR}/planner
                                                   ${PROJECT_SOURCE_DIR}/tests)
  target_compile_options(fcp_slot_main PRIVATE ${FCP_WARNINGS})
  target_compile_definitions(fcp_slot_main PRIVATE
    FCP_SLOT_BUILD_TYPE="$<CONFIG>"
    FCP_SLOT_NATIVE=$<BOOL:${FCP_NATIVE}>
    FCP_SLOT_BUILD=$<IF:$<BOOL:${FCP_BUILD_2}>,2,1>)
  # fcp_slot is the headline binary, so its link order is part of the experiment: build 2 links
  # the object files in the reverse of build 1's order (docs/prereg.md section 3). Both therefore
  # name every object file themselves and link no archive, from which the linker would take members
  # in an order of its own. A library missing here fails the link. tools/compare_builds.py checks
  # the two builds, from the link maps among other things.
  set(_fcp_slot_objects "")
  foreach(_lib IN ITEMS fcp_slot_main fcp_slot_lib fcp_micro_lib fcp_clockdiag2_lib
                        fcp_clockdiag_lib fcp_vdsp_lib fcp_in_context_lib fcp_planner fcp_bench
                        fcp_ref fcp_core)
    list(APPEND _fcp_slot_objects "$<TARGET_OBJECTS:${_lib}>")
  endforeach()
  if(FCP_BUILD_2)
    set(_fcp_slot_objects "$<LIST:REVERSE,${_fcp_slot_objects}>")
  endif()
  add_executable(fcp_slot "${_fcp_slot_objects}")
  set_target_properties(fcp_slot PROPERTIES LINKER_LANGUAGE CXX)
  target_link_libraries(fcp_slot PRIVATE "-framework Accelerate" "-framework CoreFoundation"
                                         "-framework IOKit")
  target_link_options(fcp_slot PRIVATE "LINKER:-map,$<TARGET_FILE:fcp_slot>.map")
  # The launcher (docs/launch.md): fcp_slot's attempts, their start records pushed before timing
  # and their files after, E0's and T0's parts in ascending N. Rehearsal mode so far. Its logic
  # runs on injected hooks; launch_git.cpp holds the real ones (posix_spawn and git's plumbing).
  add_library(fcp_launch_lib STATIC launch.cpp settle.cpp launch_git.cpp rule_d.cpp eval_rules.cpp
    eval_world.cpp eval_start.cpp)
  target_link_libraries(fcp_launch_lib PUBLIC fcp_slot_lib)
  target_compile_options(fcp_launch_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_launch launch_main.cpp)
  target_link_libraries(fcp_launch PRIVATE fcp_launch_lib)
  target_compile_options(fcp_launch PRIVATE ${FCP_WARNINGS})
  # The model freeze (docs/freeze.md): step 1's commit, which the test lengths' lists wait for, the
  # files made from it, and the check before the tag model-v1. Untimed.
  add_library(fcp_freeze_lib STATIC freeze.cpp)
  target_link_libraries(fcp_freeze_lib PUBLIC fcp_launch_lib fcp_analysis)
  target_include_directories(fcp_freeze_lib PUBLIC ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_freeze_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_freeze freeze_main.cpp)
  target_link_libraries(fcp_freeze PRIVATE fcp_freeze_lib)
  target_compile_options(fcp_freeze PRIVATE ${FCP_WARNINGS})
  # The list maker (docs/slot.md section 8): a slot's plan list from the planners, untimed.
  add_executable(fcp_slotlist slotlist_main.cpp)
  target_link_libraries(fcp_slotlist PRIVATE fcp_freeze_lib)
  target_include_directories(fcp_slotlist PRIVATE ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_slotlist PRIVATE ${FCP_WARNINGS})

  # The ledger reader (docs/reader.md): an attempt worked out again from its ledger, and the tables
  # of fcp_gate and fcp_outcomes. It times nothing.
  add_library(fcp_reader_lib STATIC reader.cpp eval_read.cpp)
  target_link_libraries(fcp_reader_lib PUBLIC fcp_launch_lib fcp_analysis)
  target_include_directories(fcp_reader_lib PUBLIC ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_reader_lib PRIVATE ${FCP_WARNINGS})
  add_executable(fcp_read reader_main.cpp)
  target_link_libraries(fcp_read PRIVATE fcp_reader_lib)
  target_compile_options(fcp_read PRIVATE ${FCP_WARNINGS})

  # B3m's and B4's in-context timer (docs/planners/b3m.md section 7), behind injected hooks so its
  # tests time nothing.
  add_library(fcp_in_context_lib STATIC in_context.cpp)
  target_link_libraries(fcp_in_context_lib PUBLIC fcp_bench fcp_planner)
  target_include_directories(fcp_in_context_lib PUBLIC ${PROJECT_SOURCE_DIR}/planner)
  target_compile_options(fcp_in_context_lib PRIVATE ${FCP_WARNINGS})
endif()
