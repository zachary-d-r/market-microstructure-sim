# mmsim_add_test(<name> <sources...> LIBS <libs...>)
function(mmsim_add_test name)
  cmake_parse_arguments(ARG "" "" "LIBS" ${ARGN})
  add_executable(${name} ${ARG_UNPARSED_ARGUMENTS})
  target_link_libraries(${name} PRIVATE ${ARG_LIBS} GTest::gtest_main)
  mmsim_set_warnings(${name})
  mmsim_set_sanitizers(${name})
  gtest_discover_tests(${name})
endfunction()

# Part 1
mmsim_add_test(test_order_book test_order_book.cpp LIBS mmsim_lob)
