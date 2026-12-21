cmake_minimum_required(VERSION 3.16)
project(f1tel VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(F1TEL_BUILD_TESTS "Build the unit and integration tests" ON)
option(F1TEL_BUILD_BENCH "Build the benchmark executable" ON)
option(F1TEL_WERROR "Treat compiler warnings as errors" OFF)
set(F1TEL_SANITIZE "" CACHE STRING "Sanitizer to enable: address, undefined, thread or empty")

find_package(Threads REQUIRED)

add_library(f1tel_warnings INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(f1tel_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
  if(F1TEL_WERROR)
    target_compile_options(f1tel_warnings INTERFACE -Werror)
  endif()
  if(F1TEL_SANITIZE STREQUAL "address")
    target_compile_options(f1tel_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_link_options(f1tel_warnings INTERFACE -fsanitize=address,undefined)
  elseif(F1TEL_SANITIZE STREQUAL "undefined")
    target_compile_options(f1tel_warnings INTERFACE -fsanitize=undefined -fno-sanitize-recover=all)
    target_link_options(f1tel_warnings INTERFACE -fsanitize=undefined)
  elseif(F1TEL_SANITIZE STREQUAL "thread")
    target_compile_options(f1tel_warnings INTERFACE -fsanitize=thread)
    target_link_options(f1tel_warnings INTERFACE -fsanitize=thread)
  elseif(NOT F1TEL_SANITIZE STREQUAL "")
    message(FATAL_ERROR "Unknown F1TEL_SANITIZE value '${F1TEL_SANITIZE}'")
  endif()
endif()

add_library(f1tel_core STATIC
  src/common.cpp
  src/dbc.cpp
  src/codec.cpp
  src/histogram.cpp
  src/analytics.cpp
  src/synthetic.cpp
  src/csv_source.cpp
  src/faults.cpp
  src/emitter.cpp
  src/snapshot.cpp
  src/pipeline.cpp
  src/http_server.cpp
)
target_include_directories(f1tel_core PUBLIC include)
target_link_libraries(f1tel_core PUBLIC Threads::Threads PRIVATE f1tel_warnings)
target_compile_definitions(f1tel_core PUBLIC
  F1TEL_VERSION="${PROJECT_VERSION}"
  F1TEL_DEFAULT_DBC="${CMAKE_CURRENT_SOURCE_DIR}/dbc/f1_car.dbc")

add_executable(f1tel src/main.cpp)
target_link_libraries(f1tel PRIVATE f1tel_core f1tel_warnings)

if(F1TEL_BUILD_TESTS)
  enable_testing()
  add_executable(f1tel_tests
    tests/test_main.cpp
    tests/test_dbc_codec.cpp
    tests/test_ring_histogram.cpp
    tests/test_analytics.cpp
    tests/test_sources.cpp
    tests/test_pipeline.cpp)
  target_link_libraries(f1tel_tests PRIVATE f1tel_core f1tel_warnings)
  add_test(NAME unit_and_integration COMMAND f1tel_tests)

  # Allocation test replaces global operator new, which does not mix well with sanitizers.
  if(F1TEL_SANITIZE STREQUAL "")
    add_executable(f1tel_noalloc_test tests/test_noalloc.cpp)
    target_link_libraries(f1tel_noalloc_test PRIVATE f1tel_core f1tel_warnings)
    add_test(NAME hot_path_does_not_allocate COMMAND f1tel_noalloc_test)
  endif()
endif()

if(F1TEL_BUILD_BENCH)
  add_executable(f1tel_bench bench/bench_pipeline.cpp)
  target_link_libraries(f1tel_bench PRIVATE f1tel_core f1tel_warnings)
endif()
