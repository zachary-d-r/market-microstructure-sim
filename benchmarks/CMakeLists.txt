# Benchmark executables.
#
# Numbers are only meaningful from the "benchmark" preset (build/benchmark):
# Release, -O3 -DNDEBUG on every target including mmsim_lob, no sanitizers,
# no coverage, no LTO, no -march=native, no fast-math.

if(MMSIM_ENABLE_ASAN_UBSAN OR MMSIM_ENABLE_TSAN)
  message(STATUS "Benchmarks: sanitizers are ON in this build; timings will not be representative")
endif()
if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(STATUS "Benchmarks: CMAKE_BUILD_TYPE is '${CMAKE_BUILD_TYPE}'; use the 'benchmark' preset for real numbers")
endif()

# Shared support: CLI workload/capacity options, stream generation, replay
# counting, workload analysis and CSV export. Unit-tested in
# tests/test_bench_support.cpp.
add_library(mmsim_bench bench_support.cpp)
target_include_directories(mmsim_bench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mmsim_bench PUBLIC mmsim_lob)
mmsim_set_warnings(mmsim_bench)
mmsim_set_sanitizers(mmsim_bench)

# Throughput: OrderBook vs OptimizedOrderBook on one generated stream.
add_executable(benchmark_replay benchmark_replay.cpp)
target_link_libraries(benchmark_replay PRIVATE mmsim_bench)
mmsim_set_warnings(benchmark_replay)
mmsim_set_sanitizers(benchmark_replay)

# Per-event latency distribution for both books (statistics from mmsim_lob).
add_executable(benchmark_latency benchmark_latency.cpp)
target_link_libraries(benchmark_latency PRIVATE mmsim_bench)
mmsim_set_warnings(benchmark_latency)
mmsim_set_sanitizers(benchmark_latency)

# Cache-locality comparison: std::vector vs std::list traversal.
add_executable(benchmark_locality benchmark_locality.cpp)
target_link_libraries(benchmark_locality PRIVATE mmsim_lob)
mmsim_set_warnings(benchmark_locality)
mmsim_set_sanitizers(benchmark_locality)

# Workload characterisation: event mix, rejections, book depth and matching
# activity for both books (not a timing benchmark).
add_executable(analyze_workload analyze_workload.cpp)
target_link_libraries(analyze_workload PRIVATE mmsim_bench)
mmsim_set_warnings(analyze_workload)
mmsim_set_sanitizers(analyze_workload)
