cmake_minimum_required(VERSION 3.24)

project(market_microstructure_sim
  VERSION 0.1.0
  DESCRIPTION "Limit order book, market-making simulator, and event pipeline"
  LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Global settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)   # for clangd / IDE tooling

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(MMSIM_BUILD_TESTS        "Build unit tests"                       ON)
option(MMSIM_WARNINGS_AS_ERRORS "Treat compiler warnings as errors"      OFF)
option(MMSIM_ENABLE_ASAN_UBSAN  "Build with AddressSanitizer + UBSan"    OFF)
option(MMSIM_ENABLE_TSAN        "Build with ThreadSanitizer"             OFF)
option(MMSIM_BUILD_BENCHMARKS   "Build benchmark executables"            ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Sanitizers)

# ---------------------------------------------------------------------------
# Part 1: limit order book library
# ---------------------------------------------------------------------------
add_library(mmsim_lob
  src/order_book.cpp
  src/standard_storage.cpp
  src/pooled_storage.cpp
  src/optimized_order_book.cpp
  src/replay_engine.cpp
  src/csv_parser.cpp
  src/active_order_set.cpp
  src/event_generator.cpp
  src/statistics.cpp
  src/order_pool.cpp
  src/price_level.cpp
)
target_include_directories(mmsim_lob PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
mmsim_set_warnings(mmsim_lob)
mmsim_set_sanitizers(mmsim_lob)

# Single-threaded deterministic replay + latency benchmark
add_executable(replay src/main_replay.cpp)
target_link_libraries(replay PRIVATE mmsim_lob)
mmsim_set_warnings(replay)
mmsim_set_sanitizers(replay)

# ---------------------------------------------------------------------------
# Benchmarks (build with the "benchmark" preset: Release, -O3, no sanitizers)
# ---------------------------------------------------------------------------
if(MMSIM_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(MMSIM_BUILD_TESTS)
  enable_testing()
  include(Dependencies)
  add_subdirectory(tests)
endif()
