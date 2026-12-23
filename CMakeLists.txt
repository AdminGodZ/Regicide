cmake_minimum_required(VERSION 3.30)
# The release version: the engine's name and about text, and the release workflow's file names, come from here.
project(Regicide VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(REGICIDE_NATIVE "Optimize for the host CPU (-march=native)" ON)
option(REGICIDE_LTO "Enable link-time optimization in Release builds" ON)
# Files for other people's computers need a fixed target CPU instead of the build machine's. The release builds use
# x86-64-v3 (AVX2) and apple-m1 (NEON with dot product). Set, it replaces REGICIDE_NATIVE in every build type:
# -march=<value> on x86-64, -mcpu=<value> on Arm.
set(REGICIDE_ARCH "" CACHE STRING "Target CPU, e.g. x86-64-v3 or apple-m1 (empty: REGICIDE_NATIVE decides)")
option(REGICIDE_RUNTIME_VNNI "Use AVX-VNNI for the sparse NNUE layer on capable AVX2 processors" ON)
# Release files carry their C++ runtime, so they run without a compiler's runtime libraries installed: -static on
# Windows (MinGW; the programs then import only system DLLs) and -static-libstdc++ -static-libgcc on Linux. macOS
# needs nothing: its libc++ is part of the system.
option(REGICIDE_STATIC_RUNTIME "Link the C++ runtime statically (release files)" OFF)

set(REGICIDE_ARCH_FLAGS "")
if(REGICIDE_ARCH)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    set(REGICIDE_ARCH_FLAGS -mcpu=${REGICIDE_ARCH})
  else()
    set(REGICIDE_ARCH_FLAGS -march=${REGICIDE_ARCH})
  endif()
elseif(REGICIDE_NATIVE)
  set(REGICIDE_ARCH_FLAGS $<$<CONFIG:Release>:-march=native>)
endif()

if(REGICIDE_STATIC_RUNTIME AND NOT MSVC)
  if(WIN32)
    add_link_options(-static)
  elseif(APPLE)
    # macOS: nothing to do. Release builds use Apple's clang and the system libc++ (a static Homebrew libc++ aborts
    # at start-up with typed operator new); see .github/workflows/release.yml.
  else()
    add_link_options(-static-libstdc++ -static-libgcc)
  endif()
endif()

add_library(regicide_core STATIC
  src/position.cpp
  src/movegen.cpp
  src/perft.cpp
  src/eval.cpp
  src/nnue.cpp
  src/conversion.cpp
  src/search.cpp
  src/tt.cpp
  src/bench.cpp
  src/book.cpp
)
target_include_directories(regicide_core PUBLIC src)
target_compile_definitions(regicide_core PRIVATE REGICIDE_RUNTIME_VNNI=$<BOOL:${REGICIDE_RUNTIME_VNNI}>)
# Evaluation feature set (see eval.hpp); the built-in weights match the default.
option(REGICIDE_EVAL_BANDS "Eval: two-row band patterns" ON)
target_compile_definitions(regicide_core PUBLIC REGICIDE_EVAL_BANDS=$<BOOL:${REGICIDE_EVAL_BANDS}>)
# Trained evaluation weights are compiled in with #embed (standard in C23/C++26; a Clang extension in C++ today).
# src/weights/net.bin is an optional NNUE network (RGNN); left empty, the linear eval is used.
# NNUE layer widths come from the net's header; this caps the feature transformer (per point of view), which sets
# the size of the search's accumulators.
set(REGICIDE_NNUE_MAX_FT "" CACHE STRING "Widest NNUE feature transformer this build loads (empty: 1024)")
if(REGICIDE_NNUE_MAX_FT)
  target_compile_definitions(regicide_core PUBLIC REGICIDE_NNUE_MAX_FT=${REGICIDE_NNUE_MAX_FT})
endif()
set_source_files_properties(src/eval.cpp PROPERTIES COMPILE_OPTIONS "-Wno-c23-extensions"
                            OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/weights/eval.bin;${CMAKE_SOURCE_DIR}/src/weights/net.bin")
set_source_files_properties(src/book.cpp PROPERTIES COMPILE_OPTIONS "-Wno-c23-extensions"
                            OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/src/weights/book.bin)
set_source_files_properties(src/egdb/store.cpp PROPERTIES COMPILE_OPTIONS "-Wno-c23-extensions"
                            OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/src/egdb/clock.bin)

if(MSVC)
  target_compile_options(regicide_core PUBLIC /W4)
else()
  target_compile_options(regicide_core PUBLIC -Wall -Wextra -Wpedantic ${REGICIDE_ARCH_FLAGS})
endif()

set(ipo_ok NO)
if(REGICIDE_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT ipo_ok OUTPUT ipo_msg)
  if(ipo_ok)
    # The directory default only initializes targets created below this point.
    set_property(TARGET regicide_core PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  endif()
endif()
message(STATUS "Regicide ${PROJECT_VERSION}: target CPU flags '${REGICIDE_ARCH_FLAGS}', LTO ${ipo_ok}, "
               "static runtime ${REGICIDE_STATIC_RUNTIME}")

add_executable(regicide src/main.cpp)
target_link_libraries(regicide PRIVATE regicide_core)
target_compile_definitions(regicide PRIVATE REGICIDE_VERSION="${PROJECT_VERSION}")

# CheckerBoard engine (getmove / enginecommand), also used by the match runner.
add_library(regicide_cb SHARED src/cb_api.cpp)
target_link_libraries(regicide_cb PRIVATE regicide_core)
target_compile_definitions(regicide_cb PRIVATE REGICIDE_VERSION="${PROJECT_VERSION}")
set_target_properties(regicide_cb PROPERTIES CXX_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON)
set_target_properties(regicide_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

enable_testing()
# Node count of `regicide bench` (17 positions, depth 16, built-in book and net, no endgame database). It changes with the
# search, the evaluation, the net or book moves on bench positions; update it in the same commit. Every build, native
# or portable, on every platform must give this number; the release workflow checks it through this test.
set(REGICIDE_BENCH_SIGNATURE 6613867)
add_test(NAME bench_signature COMMAND ${CMAKE_COMMAND} -DREGICIDE=$<TARGET_FILE:regicide>
         -DEXPECTED=${REGICIDE_BENCH_SIGNATURE} -P ${CMAKE_SOURCE_DIR}/cmake/check_bench.cmake)

add_executable(perft_test tests/perft_test.cpp)
target_link_libraries(perft_test PRIVATE regicide_core)
add_test(NAME perft COMMAND perft_test)

add_executable(search_test tests/search_test.cpp)
target_link_libraries(search_test PRIVATE regicide_core)
add_test(NAME search COMMAND search_test)

add_executable(fen_test tests/fen_test.cpp)
target_link_libraries(fen_test PRIVATE regicide_core)
add_test(NAME fen COMMAND fen_test)

add_executable(ttmove_test tests/ttmove_test.cpp)
target_link_libraries(ttmove_test PRIVATE regicide_core)
add_test(NAME ttmove COMMAND ttmove_test)

add_executable(eval_test tests/eval_test.cpp)
target_link_libraries(eval_test PRIVATE regicide_core)
add_test(NAME eval_builtin COMMAND eval_test)

add_executable(nnue_test tests/nnue_test.cpp)
target_link_libraries(nnue_test PRIVATE regicide_core)
# Re-run CMake when net.bin changes, so the test knows whether a net is embedded.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/weights/net.bin)
file(SIZE ${CMAKE_SOURCE_DIR}/src/weights/net.bin REGICIDE_NET_BYTES)
target_compile_definitions(nnue_test PRIVATE REGICIDE_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
                           REGICIDE_NET_BYTES=${REGICIDE_NET_BYTES})
# Random nets of several architectures (version, ft, l1, l2, buckets); the first also checks loading and the
# built-in net.
add_test(NAME nnue COMMAND nnue_test)
add_test(NAME nnue_ft512 COMMAND nnue_test 1 512 32 32 8)
add_test(NAME nnue_l1_64 COMMAND nnue_test 1 768 64 32 8)
add_test(NAME nnue_v2 COMMAND nnue_test 2 512 32 32 8)
add_test(NAME nnue_v2_wide COMMAND nnue_test 2 1024 16 32 8)
add_test(NAME nnue_v2_shapes COMMAND nnue_test 2 256 64 16 4)

add_executable(avoid_test tests/avoid_test.cpp)
target_link_libraries(avoid_test PRIVATE regicide_core)
add_test(NAME avoid COMMAND avoid_test)

add_executable(cb_api_test tests/cb_api_test.cpp)
target_link_libraries(cb_api_test PRIVATE regicide_core)
target_compile_definitions(cb_api_test PRIVATE REGICIDE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME cb_api COMMAND cb_api_test $<TARGET_FILE:regicide_cb>)

add_executable(selfplay tools/selfplay.cpp)
target_link_libraries(selfplay PRIVATE regicide_core)
add_test(NAME selfplay_positions COMMAND ${CMAKE_COMMAND} -DSELFPLAY=$<TARGET_FILE:selfplay>
         -P ${CMAKE_SOURCE_DIR}/cmake/check_selfplay.cmake)

add_executable(datagen tools/datagen.cpp)
target_link_libraries(datagen PRIVATE regicide_core)

add_executable(train tools/train.cpp)
target_link_libraries(train PRIVATE regicide_core)

add_executable(bookgen tools/bookgen.cpp)
target_link_libraries(bookgen PRIVATE regicide_core)

add_executable(lossprobe tools/lossprobe.cpp)
target_link_libraries(lossprobe PRIVATE regicide_core)

# booklab (tools/booklab): theory-table replay and decisions-to-book builder.
add_executable(booklab_replay tools/booklab/replay.cpp)
target_include_directories(booklab_replay PRIVATE tools/common)
target_link_libraries(booklab_replay PRIVATE regicide_core)
add_executable(booklab_apply tools/booklab/bookapply.cpp)
target_link_libraries(booklab_apply PRIVATE regicide_core)
add_executable(booklab_show tools/booklab/bookshow.cpp)
target_link_libraries(booklab_show PRIVATE regicide_core)
add_executable(booklab_dbscan tools/booklab/dbscan.cpp)
target_link_libraries(booklab_dbscan PRIVATE regicide_core)
add_executable(booklab_reach tools/booklab/reach.cpp)
target_link_libraries(booklab_reach PRIVATE regicide_core)
add_executable(booklab_bookcmp tools/booklab/bookcmp.cpp)
target_link_libraries(booklab_bookcmp PRIVATE regicide_core)

add_executable(truth tools/truth.cpp)
target_link_libraries(truth PRIVATE regicide_core)
add_executable(relabel_test tests/relabel_test.cpp)
target_include_directories(relabel_test PRIVATE tools)
target_link_libraries(relabel_test PRIVATE regicide_core)
add_test(NAME truth_relabel_own_value COMMAND relabel_test)

add_executable(rescore tools/rescore.cpp)
target_link_libraries(rescore PRIVATE regicide_core)

# Endgame database: library, generator and tests (self-contained; depends only on types.hpp).
add_library(regicide_egdb STATIC
  src/egdb/store.cpp
  src/egdb/codec.cpp
  src/egdb/index.cpp
  src/egdb/build.cpp
  src/egdb/verify.cpp
  src/egdb/platform.cpp
)
target_include_directories(regicide_egdb PUBLIC src)
if(NOT MSVC)
  target_compile_options(regicide_egdb PRIVATE -Wall -Wextra -Wpedantic $<$<CONFIG:Release>:-O3>)
  target_compile_options(regicide_egdb PUBLIC ${REGICIDE_ARCH_FLAGS})
endif()

add_executable(egdb_gen tools/egdb_gen.cpp)
target_link_libraries(egdb_gen PRIVATE regicide_egdb)
add_executable(egdb_clock EXCLUDE_FROM_ALL tools/egdb_clock.cpp)
target_link_libraries(egdb_clock PRIVATE regicide_egdb)

add_executable(egdb_test tests/egdb_test.cpp)
target_link_libraries(egdb_test PRIVATE regicide_egdb)
add_test(NAME egdb COMMAND egdb_test)
add_test(NAME egdb_data COMMAND egdb_test --data)
add_executable(clock_test tests/clock_test.cpp)
target_link_libraries(clock_test PRIVATE regicide_core)
add_test(NAME egdb_clock_bounds COMMAND clock_test)

# The search probes the endgame database.
set_target_properties(regicide_egdb PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(regicide_core PUBLIC regicide_egdb)

# Conversion of database wins without distance information, on a small generated database.
add_executable(conversion_test tests/conversion_test.cpp)
target_link_libraries(conversion_test PRIVATE regicide_core)
add_test(NAME conversion COMMAND conversion_test)

# Regressions for review fixes: one executable each, two of them with one ctest entry per protected behaviour.
# The ones that need an endgame database build a small one in a temporary directory (tests/test_egdb.hpp).
foreach(name lmr_isolation hash_clear book_king_run egdb_root nnue_bounds sound_score fixed_movetime
             illegal_book_entry count_key_boundaries etc_repetition conversion_lmp_disabled near_limit_pruning
             search_terms)
  add_executable(${name}_test tests/${name}_test.cpp)
  target_link_libraries(${name}_test PRIVATE regicide_core)
endforeach()
add_test(NAME lmr_isolation COMMAND lmr_isolation_test)
add_test(NAME search_terms COMMAND search_terms_test ${CMAKE_SOURCE_DIR}/experiments/search-tune/all.txt)
add_test(NAME hash_clear_evaluator COMMAND hash_clear_test evaluator)
add_test(NAME hash_clear_egdb COMMAND hash_clear_test egdb)
add_test(NAME hash_resize_refused COMMAND hash_clear_test resize)
# Under the address checker the allocator has to hand the refusal back instead of stopping the process.
set_tests_properties(hash_resize_refused PROPERTIES ENVIRONMENT "ASAN_OPTIONS=allocator_may_return_null=1")
add_test(NAME threads_refused COMMAND hash_clear_test threads)
add_test(NAME book_king_run COMMAND book_king_run_test)
add_test(NAME egdb_root COMMAND egdb_root_test)
add_test(NAME nnue_bounds COMMAND nnue_bounds_test)
add_test(NAME sound_score COMMAND sound_score_test)
add_test(NAME fixed_movetime COMMAND fixed_movetime_test)
add_test(NAME illegal_book_entry COMMAND illegal_book_entry_test)
add_test(NAME count_key_boundaries COMMAND count_key_boundaries_test)
add_test(NAME etc_repetition COMMAND etc_repetition_test)
add_test(NAME conversion_lmp_disabled COMMAND conversion_lmp_disabled_test)
add_test(NAME limit_rfp COMMAND near_limit_pruning_test rfp)
add_test(NAME limit_probcut COMMAND near_limit_pruning_test probcut)
add_test(NAME limit_singular COMMAND near_limit_pruning_test singular)

option(REGICIDE_TOOLS "Build the match tools (cbhost, match runner)" ON)
if(REGICIDE_TOOLS)
  add_subdirectory(tools)
  add_executable(jump_test tests/jump_test.cpp)
  target_link_libraries(jump_test PRIVATE regicide_core cbt_common)
  add_test(NAME jump_paths COMMAND jump_test)
  add_executable(panelgen tools/paired/panel.cpp)
  target_link_libraries(panelgen PRIVATE regicide_core)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    set(panel_dir "${CMAKE_SOURCE_DIR}/experiments/n9a")
    if(EXISTS "${panel_dir}/check.py")
      add_test(NAME n9a_paired_results COMMAND ${Python3_EXECUTABLE} -B "${panel_dir}/check.py"
               "${panel_dir}/starts.txt" "${panel_dir}/clean500k.log")
    endif()
    add_test(NAME tal_opponent COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/tal_test.py)
    add_test(NAME export_match COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/export_match_test.py
             $<TARGET_FILE:booklab_replay>)
    add_test(NAME match_egdb COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/match_egdb_test.py
             $<TARGET_FILE:egdb_gen> $<TARGET_FILE:match> $<TARGET_FILE:booklab_replay>)
    add_test(NAME training_games COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/training_games_test.py
             $<TARGET_FILE:egdb_gen> $<TARGET_FILE:datagen> $<TARGET_FILE:selfplay>)
    add_test(NAME paired_positions COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/paired_test.py
             $<TARGET_FILE:panelgen>)
  endif()

  # Generate with the engine's move generator. Independently replay with the tournament referee.
  add_executable(booklab_prove tools/booklab/prove.cpp)
  target_link_libraries(booklab_prove PRIVATE regicide_core)
  add_executable(booklab_verify tools/booklab/verify.cpp)
  target_link_libraries(booklab_verify PRIVATE cbt_common regicide_egdb)
  add_test(NAME booklab_win_certificate COMMAND ${CMAKE_COMMAND} -DGEN=$<TARGET_FILE:egdb_gen>
           -DPROVE=$<TARGET_FILE:booklab_prove> -DVERIFY=$<TARGET_FILE:booklab_verify>
           -P ${CMAKE_SOURCE_DIR}/cmake/check_certificate.cmake)
endif()
