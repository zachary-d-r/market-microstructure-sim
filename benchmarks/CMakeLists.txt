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

add_executable(benchmark_replay benchmark_replay.cpp)
target_link_libraries(benchmark_replay PRIVATE mmsim_lob)
mmsim_set_warnings(benchmark_replay)
mmsim_set_sanitizers(benchmark_replay)
