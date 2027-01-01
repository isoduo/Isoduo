cmake_minimum_required(VERSION 3.25)

set(identity_case "components.removalWaitsForActionAndStaleHandleStaysInvalid")
set(independent_case "components.labelsAssociateByTargetId")

execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}"
  --no-tests=error --output-on-failure -R "^components[.]removalWaitsForActionAndStaleHandleStaysInvalid$"
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${COMPONENT_TESTS}"
  "--gtest_filter=${identity_case}:${independent_case}"
  --gtest_shuffle --gtest_random_seed=7 --gtest_repeat=8
  OUTPUT_VARIABLE shuffled OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "\\[ RUN +\\] components[.][A-Za-z]+" runs "${shuffled}")
list(LENGTH runs run_count)
if(NOT run_count EQUAL 16)
  message(FATAL_ERROR "Expected both cases to run in every shuffled iteration:\n${shuffled}")
endif()
set(first_cases)
foreach(index RANGE 0 14 2)
  list(GET runs ${index} first_case)
  list(APPEND first_cases "${first_case}")
endforeach()
list(REMOVE_DUPLICATES first_cases)
list(LENGTH first_cases order_count)
if(NOT order_count EQUAL 2)
  message(FATAL_ERROR "Expected both test orders across shuffled iterations:\n${shuffled}")
endif()
message("${shuffled}")
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}"
  --no-tests=error --output-on-failure --parallel 2
  -R "^components[.](removalWaitsForActionAndStaleHandleStaysInvalid|labelsAssociateByTargetId)$"
  COMMAND_ERROR_IS_FATAL ANY)
