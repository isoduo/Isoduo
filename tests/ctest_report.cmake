cmake_minimum_required(VERSION 3.25)

set(work "${BUILD_DIR}/ctest-report-fixture")
file(MAKE_DIRECTORY "${work}")
file(REMOVE "${work}/marker")
file(WRITE "${work}/once.cmake" [=[
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/marker")
  file(TOUCH "${CMAKE_CURRENT_LIST_DIR}/marker")
  message(FATAL_ERROR "Expected activation count 1, actual 0")
endif()
]=])
file(WRITE "${work}/CTestTestfile.cmake"
  "add_test(legacy \"${CMAKE_COMMAND}\" -E true)\n"
  "add_test(Button.fixture \"${CMAKE_COMMAND}\" -P \"${work}/once.cmake\")\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
  "-DREPORT_DIR=${work}/results" "-DCASE=Button.fixture"
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
  RESULT_VARIABLE result)
if(result EQUAL 0 OR NOT EXISTS "${work}/results/first.xml"
    OR NOT EXISTS "${work}/results/retry.xml")
  message(FATAL_ERROR "Expected a failing first verdict and separate retry evidence")
endif()
file(READ "${work}/results/first.xml" first)
file(READ "${work}/results/retry.xml" retry)
if(NOT first MATCHES "status=\"fail\"" OR NOT retry MATCHES "status=\"run\""
    OR NOT first MATCHES "Expected activation count 1, actual 0"
    OR first MATCHES "name=\"legacy\"")
  message(FATAL_ERROR "Expected one selected failure and a passing diagnostic retry")
endif()

function(expect_rejection expected)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
    "-DREPORT_DIR=${work}/negative" ${ARGN}
    -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(result EQUAL 0 OR NOT "${output}${errors}" MATCHES "${expected}")
    message(FATAL_ERROR "Expected rejection / ${expected}: ${output}${errors}")
  endif()
endfunction()

expect_rejection("selection did not resolve" "-DCASE=Button.missing")
file(APPEND "${work}/CTestTestfile.cmake"
  "add_test(skipped \"${CMAKE_COMMAND}\" -E false)\n"
  "set_tests_properties(skipped PROPERTIES SKIP_RETURN_CODE 1)\n")
expect_rejection("First CTest run failed" "-DCASE=skipped")

file(APPEND "${work}/CTestTestfile.cmake" "add_test(legacy \"${CMAKE_COMMAND}\" -E true)\n")
expect_rejection("Duplicate CTest name" "-DCASE=Button.fixture")
