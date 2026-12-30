# Discover cases independently while retaining the existing executable targets.
function(discover_headless_cases suite)
  target_link_libraries(isoduo_${suite}_tests PRIVATE isoduo_gmock_main)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND suite STREQUAL "word_select")
    add_library(isoduo_icu_unavailable SHARED "${PROJECT_SOURCE_DIR}/tests/word_select_icu_unavailable.cpp")
    isoduo_target(isoduo_icu_unavailable)
    if(ISODUO_LLVM_COVERAGE)
      # The coverage collector expects profiles from the test executable only.
      target_compile_options(isoduo_icu_unavailable PRIVATE -fno-profile-instr-generate -fno-coverage-mapping)
      # Clang links the profiling runtime if the positive link flag is present.
      get_target_property(icu_link_options isoduo_icu_unavailable LINK_OPTIONS)
      list(REMOVE_ITEM icu_link_options -fprofile-instr-generate)
      set_property(TARGET isoduo_icu_unavailable PROPERTY LINK_OPTIONS "${icu_link_options}")
    endif()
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
    if(ISODUO_LLVM_COVERAGE)
      add_test(NAME llvm_coverage_icu_unavailable COMMAND "${CMAKE_COMMAND}"
        "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DTEST_EXE=$<TARGET_FILE:isoduo_word_select_tests>"
        "-DCLANG_VERSION=${CMAKE_CXX_COMPILER_VERSION}"
        -P "${PROJECT_SOURCE_DIR}/tests/word_select_coverage.cmake")
    endif()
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
  "-DTARGET_SYSTEM=${CMAKE_SYSTEM_NAME}" "-DDESKTOP=${ISODUO_BUILD_DESKTOP}" "-DTESTING=${ISODUO_BUILD_TESTING}"
  "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
  "-DLATER=${PROJECT_SOURCE_DIR}/tests/case_inventory_later.tsv"
  "-DCOMPONENT=${PROJECT_SOURCE_DIR}/tests/component_case_inventory.tsv"
  "-DADDITIONS=${PROJECT_SOURCE_DIR}/tests/headless_case_additions.tsv"
  "-DINVENTORY=${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.tsv"
  -P "${PROJECT_SOURCE_DIR}/tests/headless_case_inventory.cmake")

add_test(NAME headless_case_inventory_fixture COMMAND "${CMAKE_COMMAND}"
  -P "${PROJECT_SOURCE_DIR}/tests/headless_case_inventory_test.cmake")
