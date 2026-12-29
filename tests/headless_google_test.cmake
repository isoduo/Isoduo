# Discover cases independently while retaining the existing executable targets.
function(discover_headless_cases suite)
  target_link_libraries(isoduo_${suite}_tests PRIVATE isoduo_gmock_main)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND suite STREQUAL "word_select")
    add_library(isoduo_icu_unavailable SHARED "${PROJECT_SOURCE_DIR}/tests/word_select_icu_unavailable.cpp")
    isoduo_target(isoduo_icu_unavailable)
    set_target_properties(isoduo_icu_unavailable PROPERTIES OUTPUT_NAME icuuc
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/word-select-no-icu")
    add_custom_command(TARGET isoduo_icu_unavailable POST_BUILD
      COMMAND "${CMAKE_COMMAND}" "-DSTUB=$<TARGET_FILE:isoduo_icu_unavailable>"
        -P "${PROJECT_SOURCE_DIR}/tests/word_select_icu_unavailable.cmake" VERBATIM)
    add_dependencies(isoduo_word_select_tests isoduo_icu_unavailable)
    gtest_discover_tests(isoduo_word_select_tests TEST_FILTER "word_select_icu_unavailable.*"
      PROPERTIES LABELS primary_core ENVIRONMENT "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:isoduo_icu_unavailable>")
    gtest_discover_tests(isoduo_word_select_tests TEST_FILTER "*-word_select_icu_unavailable.*"
      PROPERTIES LABELS primary_core)
  elseif(ISODUO_LINUX_SANITIZERS AND suite MATCHES "^(list_page|public_api_failure|tick_wait)$")
    # GoogleTest forwards PROPERTIES as a list to its discovery script.
    string(REPLACE ";" "\\;" environment "${isoduo_sanitizer_environment}")
    gtest_discover_tests(isoduo_${suite}_tests NO_PRETTY_VALUES
      PROPERTIES LABELS "primary_core\;linux_sanitizers"
      ENVIRONMENT "${environment}" ${ARGN})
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
