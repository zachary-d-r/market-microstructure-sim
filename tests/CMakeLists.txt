# mmsim_add_test(<name> <sources...> LIBS <libs...> [TIMEOUT <seconds>])
# TIMEOUT is per test case and defaults to 10 seconds.
function(mmsim_add_test name)
  cmake_parse_arguments(ARG "" "TIMEOUT" "LIBS" ${ARGN})
  if(NOT ARG_TIMEOUT)
    set(ARG_TIMEOUT 10)
  endif()
  add_executable(${name} ${ARG_UNPARSED_ARGUMENTS})
  target_link_libraries(${name} PRIVATE ${ARG_LIBS} GTest::gtest_main)
  mmsim_set_warnings(${name})
  mmsim_set_sanitizers(${name})
  # TIMEOUT turns an infinite loop (e.g. in matching) into a reported failure.
  gtest_discover_tests(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
endfunction()

# Part 1
mmsim_add_test(test_order_book test_order_book.cpp LIBS mmsim_lob)
mmsim_add_test(test_replay_engine test_replay_engine.cpp LIBS mmsim_lob)
mmsim_add_test(test_csv_parser test_csv_parser.cpp LIBS mmsim_lob)
# The randomized stress case takes ~14 s under ASan/UBSan.
mmsim_add_test(test_active_order_set test_active_order_set.cpp LIBS mmsim_lob TIMEOUT 60)

# The 1M-event stress test needs more than 10 s under ASan/UBSan.
mmsim_add_test(test_event_generator test_event_generator.cpp LIBS mmsim_lob TIMEOUT 120)
mmsim_add_test(test_event_generator_workload test_event_generator_workload.cpp LIBS mmsim_lob TIMEOUT 300)
mmsim_add_test(test_statistics test_statistics.cpp LIBS mmsim_lob)
mmsim_add_test(test_order_pool test_order_pool.cpp LIBS mmsim_lob)
mmsim_add_test(test_price_level test_price_level.cpp LIBS mmsim_lob)
mmsim_add_test(test_optimized_order_book test_optimized_order_book.cpp LIBS mmsim_lob TIMEOUT 60)

# Benchmark support library (only exists when benchmarks are built).
if(TARGET mmsim_bench)
  mmsim_add_test(test_bench_support test_bench_support.cpp LIBS mmsim_bench)
endif()
