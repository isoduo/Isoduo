option(ISODUO_REQUIRE_CLANG_TIDY "Require the Clang static analysis tools for local builds" OFF)
get_filename_component(compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(ISODUO_CLANG_TIDY NAMES clang-tidy HINTS "${compiler_dir}" "C:/Program Files/LLVM/bin")
get_filename_component(tidy_dir "${ISODUO_CLANG_TIDY}" DIRECTORY)
find_program(ISODUO_CLANG_QUERY NAMES clang-query HINTS "${tidy_dir}" "${compiler_dir}")

if(ISODUO_CLANG_TIDY AND ISODUO_CLANG_QUERY)
  include("${CMAKE_CURRENT_LIST_DIR}/analysis_preview.cmake")
  find_analysis_scanner(ISODUO_CLANG_SCAN_DEPS "${ISODUO_CLANG_TIDY}")
  if(NOT EXISTS "${ISODUO_CLANG_SCAN_DEPS}" OR IS_DIRECTORY "${ISODUO_CLANG_SCAN_DEPS}")
    set(ISODUO_CLANG_SCAN_DEPS "")
    if("$ENV{CI}")
      message(FATAL_ERROR "clang-scan-deps is required for the CI analysis preview fixture")
    endif()
    message(STATUS "Omitting analysis_preview_fixtures because clang-scan-deps is unavailable")
  endif()
  # Source archives have no revision history and use separate release checks.
  set(analysis_preview OFF)
  if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
    set(analysis_preview ON)
  endif()
  set(ISODUO_ANALYSIS_SHARDS "" CACHE STRING "Clang shards per category (1 to 4, empty uses environment or 4)")
  foreach(test IN ITEMS identifier_naming identifier_naming_fixtures naming_coverage_fixtures
      analysis_shard_fixtures analysis_preview_fixtures empty_catch empty_catch_fixtures
      exception_escape exception_escape_fixtures cpp_diagnostics cpp_diagnostics_fixtures)
    if(test STREQUAL "analysis_preview_fixtures" AND (NOT Git_FOUND OR NOT ISODUO_CLANG_SCAN_DEPS))
      continue()
    endif()
    add_test(NAME ${test} COMMAND "${CMAKE_COMMAND}"
      "-DCLANG_TIDY=${ISODUO_CLANG_TIDY}"
      "-DCLANG_QUERY=${ISODUO_CLANG_QUERY}"
      "-DCLANG_SCAN_DEPS=${ISODUO_CLANG_SCAN_DEPS}"
      "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
      "-DCXX_MSVC_FRONTEND=${MSVC}"
      "-DANALYSIS_PREVIEW=${analysis_preview}"
      "-DISODUO_ANALYSIS_SHARDS=${ISODUO_ANALYSIS_SHARDS}"
      "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
      -P "${CMAKE_CURRENT_LIST_DIR}/${test}.cmake")
    set_property(TEST ${test} APPEND PROPERTY LABELS static-analysis)
  endforeach()
  # Each category runs up to four Clang shards of its own.
  set_tests_properties(identifier_naming empty_catch exception_escape cpp_diagnostics PROPERTIES PROCESSORS 4)
elseif(ISODUO_REQUIRE_CLANG_TIDY OR "$ENV{CI}")
  message(FATAL_ERROR "clang-tidy and clang-query are required for the static analysis CTests")
else()
  add_executable(isoduo_skip_identifier_naming "${CMAKE_CURRENT_LIST_DIR}/identifier_naming/skip.cpp")
  isoduo_target(isoduo_skip_identifier_naming)
  add_test(NAME identifier_naming COMMAND isoduo_skip_identifier_naming)
  add_test(NAME empty_catch COMMAND isoduo_skip_identifier_naming)
  add_test(NAME exception_escape COMMAND isoduo_skip_identifier_naming)
  add_test(NAME cpp_diagnostics COMMAND isoduo_skip_identifier_naming)
  set_tests_properties(identifier_naming empty_catch exception_escape cpp_diagnostics PROPERTIES
    SKIP_RETURN_CODE 77 LABELS static-analysis)
endif()
