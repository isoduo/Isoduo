cmake_minimum_required(VERSION 3.25)

set(fixtures "${CMAKE_CURRENT_LIST_DIR}/exception_escape")
foreach(sample IN ITEMS allowed bad)
  set(source "${BUILD_DIR}/exception_escape/${sample}.cpp")
  configure_file("${fixtures}/${sample}.cpp.txt" "${source}" COPYONLY)
  execute_process(
    COMMAND "${CLANG_TIDY}" "--config-file=${SOURCE_DIR}/.clang-tidy"
      "--checks=-*,bugprone-exception-escape" "${source}" -- -std=c++20
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(sample STREQUAL "bad")
    string(REGEX MATCHALL "\\[bugprone-exception-escape,-warnings-as-errors\\]" diagnostics "${output}")
    list(LENGTH diagnostics count)
    if(NOT result STREQUAL "1" OR NOT count EQUAL 2)
      message(FATAL_ERROR "Expected two exception-escape errors. Exit ${result}\n${output}${errors}")
    endif()
    message(STATUS "Bad fixture: clang-tidy exit ${result}\n${output}${errors}")
  elseif(NOT result STREQUAL "0" OR output MATCHES "\\[bugprone-exception-escape")
    message(FATAL_ERROR "Expected clang-tidy to accept handled and propagating exceptions. Exit ${result}\n${output}${errors}")
  else()
    message(STATUS "Allowed fixture: clang-tidy exit ${result}")
  endif()
endforeach()
