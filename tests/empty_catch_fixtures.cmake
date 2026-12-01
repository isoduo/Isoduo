cmake_minimum_required(VERSION 3.25)

set(fixtures "${CMAKE_CURRENT_LIST_DIR}/empty_catch")
foreach(sample IN ITEMS allowed bad)
  set(source "${BUILD_DIR}/empty_catch/${sample}.cpp")
  configure_file("${fixtures}/${sample}.cpp.txt" "${source}" COPYONLY)
  execute_process(
    COMMAND "${CLANG_TIDY}" "--config-file=${SOURCE_DIR}/.clang-tidy"
      "--checks=-*,bugprone-empty-catch" "${source}" -- -std=c++20
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(sample STREQUAL "bad")
    string(REGEX MATCHALL "\\[bugprone-empty-catch,-warnings-as-errors\\]" diagnostics "${output}")
    list(LENGTH diagnostics count)
    if(NOT result STREQUAL "1" OR NOT count EQUAL 2)
      message(FATAL_ERROR "Expected two empty-catch errors. Exit ${result}\n${output}${errors}")
    endif()
    message(STATUS "Bad fixture: clang-tidy exit ${result}\n${output}${errors}")
  elseif(NOT result STREQUAL "0")
    message(FATAL_ERROR "Expected clang-tidy to accept the rethrow. Exit ${result}\n${output}${errors}")
  else()
    message(STATUS "Allowed fixture: clang-tidy exit ${result}")
  endif()
endforeach()
