cmake_minimum_required(VERSION 3.25)

# Exercise actual CTest registration without configuring compilers or running
# analysis. Stand-ins for the two installed tools are never invoked.
set(root "${CMAKE_CURRENT_BINARY_DIR}/preview-prerequisites")
file(WRITE "${root}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(PreviewPrerequisites NONE)
enable_testing()
set(ISODUO_CLANG_TIDY "${CMAKE_COMMAND}")
set(ISODUO_CLANG_QUERY "${CMAKE_COMMAND}")
include("${REGISTRATION}")
]=])

function(check_missing tool option)
  set(dir "${root}/${tool}")
  set(configure "${CMAKE_COMMAND}" -S "${root}" -B "${dir}" -G "${GENERATOR}"
    "-DREGISTRATION=${CMAKE_CURRENT_LIST_DIR}/register_verification.cmake" "${option}")
  set(ENV{CI} false)
  execute_process(COMMAND ${configure} COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${dir}" -N
    OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
  foreach(test IN ITEMS identifier_naming empty_catch exception_escape cpp_diagnostics analysis_shard_fixtures
      verification_verdict verification_comparison)
    if(NOT inventory MATCHES ": ${test}[\r\n]")
      message(FATAL_ERROR "Lost ${test} without ${tool}: ${inventory}")
    endif()
  endforeach()
  if(inventory MATCHES "analysis_preview_fixtures" OR
     (tool STREQUAL "Git" AND inventory MATCHES "verification_preview") OR
     (tool STREQUAL "clang-scan-deps" AND NOT inventory MATCHES "verification_preview"))
    message(FATAL_ERROR "Wrong preview inventory without ${tool}: ${inventory}")
  endif()

  set(ENV{CI} true)
  execute_process(COMMAND ${configure} RESULT_VARIABLE result ERROR_VARIABLE error)
  if(result STREQUAL "0" OR NOT error MATCHES "${tool} .*required")
    message(FATAL_ERROR "CI must require ${tool}: ${error}")
  endif()
endfunction()

check_missing(Git -DCMAKE_DISABLE_FIND_PACKAGE_Git=ON)
find_package(Git 2.23 QUIET)
if(Git_FOUND)
  check_missing(clang-scan-deps -DISODUO_CLANG_SCAN_DEPS:FILEPATH=)
endif()
