cmake_minimum_required(VERSION 3.16)
project(ccb C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Default to an optimized build when the caller does not pick one.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Werror -Wpedantic)

# Sanitizers for the test build: cmake -S . -B build -DCCB_SANITIZE=ON
option(CCB_SANITIZE "Build with ASan+UBSan+LSan" OFF)
if(CCB_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Static release binary: cmake --preset release (or -DCCB_STATIC_RELEASE=ON).
# Links only the ccb executable with -static and strips it. Dev and
# sanitizer builds stay dynamic and unstripped. ASan cannot link
# statically, so the two options are mutually exclusive.
option(CCB_STATIC_RELEASE "Link ccb statically and strip it (release only)" OFF)
if(CCB_STATIC_RELEASE AND CCB_SANITIZE)
  message(FATAL_ERROR "CCB_STATIC_RELEASE and CCB_SANITIZE are mutually exclusive: ASan does not work with a static binary")
endif()

# Core library: every module except the entry point.
file(GLOB CCB_CORE_SOURCES CONFIGURE_DEPENDS src/*.c)
list(REMOVE_ITEM CCB_CORE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.c)
add_library(ccb_core STATIC ${CCB_CORE_SOURCES})
target_include_directories(ccb_core PUBLIC src)

# Pthreads, for the parallel task executor only (ccb_sched). The
# pipeline itself stays sequential; no other module spawns threads.
find_package(Threads REQUIRED)
target_link_libraries(ccb_core PUBLIC Threads::Threads)

add_executable(ccb src/main.c)
target_link_libraries(ccb PRIVATE ccb_core)
if(CCB_STATIC_RELEASE)
  target_link_options(ccb PRIVATE -static)
  add_custom_command(TARGET ccb POST_BUILD
    COMMAND ${CMAKE_STRIP} $<TARGET_FILE:ccb>
    COMMENT "Stripping release binary")
endif()

enable_testing()
file(GLOB CCB_TEST_SOURCES CONFIGURE_DEPENDS tests/test_*.c)
foreach(test_src ${CCB_TEST_SOURCES})
  get_filename_component(test_name ${test_src} NAME_WE)
  add_executable(${test_name} ${test_src})
  target_link_libraries(${test_name} PRIVATE ccb_core)
  if(test_name STREQUAL "test_dex_contents")
    # Runs two real `ccb build`s (kotlinc + d8 on the stdlib).
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 600)
  elseif(test_name STREQUAL "test_cache_outputs")
    # Runs six real `ccb build`s (hello + AAR variants, with
    # deleted/truncated intermediates between rebuilds).
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 600)
  elseif(test_name STREQUAL "test_cache_regression")
    # Runs ~25 real `ccb build`s (hello mutation series, AAR
    # variants, cmake) plus keytool/apksigner subprocesses.
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 900)
  elseif(test_name STREQUAL "test_dexcheck")
    # Runs three real `ccb build`s (hello, hello --aab, negative)
    # plus kotlinc/d8 subprocesses.
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 900)
  elseif(test_name STREQUAL "test_r8_minify")
    # Runs two real `ccb build`s (debug + release R8 on the stdlib).
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 600)
  elseif(test_name STREQUAL "test_kotlinc_daemon")
    # Runs four real `ccb build`s (cold + warm daemon builds, stale
    # daemon rebuild, clean) plus a stop poll bounded by the 180 s
    # idle timeout; the live half takes a few minutes, longer under
    # ASan (the post-kotlinc pipeline alone is ~95 s there).
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 900)
  elseif(test_name STREQUAL "test_library")
    # Builds a standalone library, three consuming apps (path project,
    # built .aar file, Maven coordinates) plus kotlinc/d8 subprocesses.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 900)
  elseif(test_name STREQUAL "test_native")
    # Runs five real `ccb build`s (native, native rebuild after a
    # header change, cmake, java-only, java-only control) plus
    # kotlinc/d8 subprocesses.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 900)
  elseif(test_name STREQUAL "test_profiler")
    # CLI half needs the binary (fixture records, no toolchain);
    # unit half runs without it.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_profiler_build")
    # Cold + no-op + incremental hello builds with --profile and
    # `ccb explain` (Phase E acceptance).
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 600)
  elseif(test_name STREQUAL "test_deps")
    # Runs `ccb deps` (+ --why) on a fixture project; offline
    # (file:// fixture repo), needs no SDK.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_check_cli")
    # Runs `ccb check` (human + JSON) on three fixture projects;
    # needs the toolchain, so it skips when the SDK is missing.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_mcp")
    # Drives `ccb mcp` over a socketpair; the build tool's dry-run
    # and explain calls spawn a child `ccb build`, so they skip
    # without a toolchain.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_apk")
    # Runs `ccb apk` (human + JSON) on synthetic fixture APKs;
    # no SDK needed, fast.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_watch_build")
    # Spawns `ccb watch` on a hello project, touches a layout file
    # then a Kotlin file, and asserts each rebuild ran only its own
    # tasks; needs the toolchain, so it skips when the SDK is missing.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 600)
  elseif(test_name STREQUAL "test_tui_cli")
    # Runs `ccb tui` with piped stdio (non-TTY refusal) and arg
    # validation only; no toolchain, no build.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_cli_help")
    # Runs `ccb help` / `ccb <cmd> --help` for every command; no
    # toolchain, no build.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
  elseif(test_name STREQUAL "test_device_picker")
    # Device and install CLI checks must run, not silently skip.
    add_test(NAME ${test_name} COMMAND ${test_name} $<TARGET_FILE:ccb>)
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 30)
  else()
    add_test(NAME ${test_name} COMMAND ${test_name})
  endif()
endforeach()

# --- BEGIN fuzz harnesses (worker W-B; append-only, do not edit above) ---
# Standalone fuzz harness for the flow parser (tests/fuzz_analyze_flow.c).
# It is named fuzz_* on purpose so the test_* GLOB above does not pick
# it up twice. The harness takes file or directory paths on argv (a
# directory contributes only its matching extension) and exits nonzero
# only on a crash/sanitizer abort; parser diagnostics are normal output.
# The ctest entry runs it over the existing never-crash corpus.
add_executable(fuzz_analyze_flow tests/fuzz_analyze_flow.c)
target_link_libraries(fuzz_analyze_flow PRIVATE ccb_core)
add_test(NAME fuzz_analyze_flow
  COMMAND fuzz_analyze_flow ${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus/analyze)
# --- END fuzz harnesses (worker W-B) ---

# Test labels: speed (fast/slow) + area. Every test gets exactly one of
# each. `ctest -L fast` is the quick gate (no real Android build, seconds);
# `ctest -L <area>` runs one area; plain `ctest` runs the full suite.
# fast counts: config 2, setup 3, pipeline 11, analyze 18, tui 3,
# misc 9, graph 2, apk 1, profiler 1, maven 1 (= 51).
# slow counts: pipeline 6, dexcheck 1, daemon 1, maven 1, modules 1,
# library 1, native 1, analyze 1, profiler 1 (= 14).
set_tests_properties(test_config test_toml
  PROPERTIES LABELS "fast;config")
set_tests_properties(test_sdk_tools test_setup test_find_adb
  PROPERTIES LABELS "fast;setup")
set_tests_properties(test_aar_dex test_bundle test_cache test_cache_meta test_d8_heap
  test_manifest_merge test_pipeline_shared test_probes test_resns
  test_resolved test_watch
  PROPERTIES LABELS "fast;pipeline")
set_tests_properties(test_analyze_checks test_analyze_check
  test_analyze_correctness_a
  test_analyze_correctness_b test_analyze_correctness_c test_analyze_diff
  test_analyze_flow test_analyze_handlers test_analyze_lsp
  test_analyze_phase2 test_analyze_project test_analyze_resources
  test_analyze_slices23 test_analyze_trace test_analyze_tree
  test_analyze_watch test_mcp fuzz_analyze_flow
  PROPERTIES LABELS "fast;analyze")
set_tests_properties(test_hash test_json test_proc test_str test_zip test_repro
  test_init_gaps test_cli_help test_device_picker
  PROPERTIES LABELS "fast;misc")
set_tests_properties(test_graph test_sched PROPERTIES LABELS "fast;graph")
set_tests_properties(test_tui test_tui_cli test_panel PROPERTIES LABELS "fast;tui")
set_tests_properties(test_apk PROPERTIES LABELS "fast;apk")
set_tests_properties(test_profiler PROPERTIES LABELS "fast;profiler")
set_tests_properties(test_profiler_build PROPERTIES LABELS "slow;profiler")
set_tests_properties(test_deps PROPERTIES LABELS "fast;maven")
set_tests_properties(test_aab test_dex_contents test_r8_minify
  test_cache_outputs test_cache_regression test_watch_build
  PROPERTIES LABELS "slow;pipeline")
set_tests_properties(test_dexcheck PROPERTIES LABELS "slow;dexcheck")
set_tests_properties(test_kotlinc_daemon PROPERTIES LABELS "slow;daemon")
set_tests_properties(test_maven PROPERTIES LABELS "slow;maven")
set_tests_properties(test_modules PROPERTIES LABELS "slow;modules")
set_tests_properties(test_library PROPERTIES LABELS "slow;library")
set_tests_properties(test_native PROPERTIES LABELS "slow;native")
set_tests_properties(test_check_cli PROPERTIES LABELS "slow;analyze")
