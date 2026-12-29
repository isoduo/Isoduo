# Discover cases independently while retaining the existing executable targets.
function(discover_headless_cases suite)
  target_link_libraries(isoduo_${suite}_tests PRIVATE isoduo_gmock_main)
  if(ISODUO_LINUX_SANITIZERS AND suite MATCHES "^(list_page|public_api_failure|tick_wait)$")
    gtest_discover_tests(isoduo_${suite}_tests NO_PRETTY_VALUES
      PROPERTIES LABELS "primary_core;linux_sanitizers"
      ENVIRONMENT "${isoduo_sanitizer_environment}" ${ARGN})
  else()
    gtest_discover_tests(isoduo_${suite}_tests NO_PRETTY_VALUES
      PROPERTIES LABELS primary_core ${ARGN})
  endif()
endfunction()

add_test(NAME headless_case_inventory COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
  "-DTARGET_SYSTEM=${CMAKE_SYSTEM_NAME}" "-DDESKTOP=${ISODUO_BUILD_DESKTOP}"
  "-DADDITIONS=${PROJECT_SOURCE_DIR}/tests/headless_case_additions.tsv"
  "-DINVENTORY=${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.tsv"
  -P "${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.cmake")

add_test(NAME headless_case_inventory_fixture COMMAND "${CMAKE_COMMAND}"
  -P "${PROJECT_SOURCE_DIR}/tests/headless_case_inventory_test.cmake")
