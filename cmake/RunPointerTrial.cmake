cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/ci/BuildStamp.cmake")
set(build "${CMAKE_CURRENT_LIST_DIR}/../build/Release")
set(report "${build}/pointer-trial.xml")
if(START)
  string(TIMESTAMP start "%s" UTC)
  file(WRITE "${build}/pointer-trial-start.txt" "${start}")
  return()
endif()

file(REMOVE "${report}" "${build}/pointer-trial-metadata.txt")
file(READ "${build}/source-revision.txt" source)
is_clean_build_stamp("${source}" "$ENV{GITHUB_SHA}" clean)
if(NOT clean)
  message(FATAL_ERROR "Pointer trial requires the clean workflow revision")
endif()
file(STRINGS "${build}/CMakeCache.txt" config REGEX "^CMAKE_BUILD_TYPE:STRING=")
file(STRINGS "${build}/CMakeCache.txt" compiler REGEX "^CMAKE_CXX_COMPILER:[^=]+=")
if(NOT config STREQUAL "CMAKE_BUILD_TYPE:STRING=Release" OR
   NOT compiler MATCHES "[/\\\\]clang-cl(\\.exe)?$")
  message(FATAL_ERROR "Pointer trial requires Windows clang-cl Release")
endif()

execute_process(
  COMMAND ${CMAKE_CTEST_COMMAND} --test-dir "${build}"
    --no-tests=error --output-on-failure -R "^pointer_trial_(web|material)_RI" --output-junit "${report}"
  RESULT_VARIABLE result)
file(READ "${build}/pointer-trial-start.txt" start)
string(TIMESTAMP end "%s" UTC)
math(EXPR duration "${end} - ${start}")
file(WRITE "${build}/pointer-trial-metadata.txt"
  "revision=$ENV{GITHUB_SHA}\nconfiguration=windows-clang-cl-release\nrunner_duration_seconds=${duration}\nctest_result=${result}\n")
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Pointer trial CTest execution failed")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/PointerTrialInventory.cmake")
