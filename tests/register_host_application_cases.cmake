include(GoogleTest)

# Keep the original CTest suite name as a prefix for focused selections.
function(register_host_application_cases suite target)
  target_link_libraries(${target} PRIVATE isoduo_gmock_main)
  gtest_discover_tests(${target} TEST_PREFIX "${suite}." PROPERTIES ${ARGN})
endfunction()
