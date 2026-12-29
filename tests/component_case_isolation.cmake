cmake_minimum_required(VERSION 3.25)

set(identity_case "components.removalWaitsForActionAndStaleHandleStaysInvalid")
set(independent_case "components.labelsAssociateByTargetId")

execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}"
  --no-tests=error --output-on-failure -R "^components[.]removalWaitsForActionAndStaleHandleStaysInvalid$"
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${COMPONENT_TESTS}"
  "--gtest_filter=${identity_case}:${independent_case}"
  --gtest_fail_if_no_test_selected --gtest_shuffle --gtest_random_seed=7 --gtest_repeat=2
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}"
  --no-tests=error --output-on-failure --parallel 2
  -R "^components[.](removalWaitsForActionAndStaleHandleStaysInvalid|labelsAssociateByTargetId)$"
  COMMAND_ERROR_IS_FATAL ANY)
