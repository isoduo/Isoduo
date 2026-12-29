cmake_minimum_required(VERSION 3.25)

execute_process(COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/trial.cmake"
  RESULT_VARIABLE wrapper_result ERROR_VARIABLE wrapper_error)
if(NOT wrapper_result STREQUAL "1" OR
   NOT wrapper_error MATCHES "PR03 UNAVAILABLE requires a disposable GitHub-hosted Windows profile")
  message(FATAL_ERROR "PR03 wrapper did not refuse the local profile (${wrapper_result}): ${wrapper_error}")
endif()

string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef token)
set(fixture "${CMAKE_CURRENT_BINARY_DIR}/pr03-missing-${token}/Ubuntu-Regular.ttf")
if(EXISTS "${fixture}")
  message(FATAL_ERROR "PR03 guard requires a nonexistent fixture")
endif()
execute_process(COMMAND "${TRIAL_PROGRAM}" --disposable-profile "${fixture}"
  RESULT_VARIABLE trial_result ERROR_VARIABLE trial_error)
if(NOT trial_result STREQUAL "77" OR
   NOT trial_error MATCHES "PR03 UNAVAILABLE requires an isolated GitHub-hosted profile")
  message(FATAL_ERROR "PR03 executable did not refuse the local profile (${trial_result}): ${trial_error}")
endif()
