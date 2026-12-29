# Discover cases independently while retaining the existing executable targets.
function(discover_headless_cases suite)
  target_link_libraries(isoduo_${suite}_tests PRIVATE isoduo_gmock_main)
  gtest_discover_tests(isoduo_${suite}_tests NO_PRETTY_VALUES
    PROPERTIES LABELS "primary_core")
endfunction()

add_test(NAME headless_case_inventory COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
  "-DTARGET_SYSTEM=${CMAKE_SYSTEM_NAME}"
  "-DINVENTORY=${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.tsv"
  -P "${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.cmake")
