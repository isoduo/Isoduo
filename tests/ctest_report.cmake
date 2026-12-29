cmake_minimum_required(VERSION 3.25)

# The fixture directory is interpolated into generated CMake source.
file(TO_CMAKE_PATH "${BUILD_DIR}/ctest-report-fixture" work)
file(MAKE_DIRECTORY "${work}")
if(NOT FIXTURE_CHILD)
  set(sentinel "${work}/host-summary.md")
  file(WRITE "${sentinel}" "real job summary\n")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "GITHUB_STEP_SUMMARY=${sentinel}"
    "${CMAKE_COMMAND}" "-DBUILD_DIR=${BUILD_DIR}" -DFIXTURE_CHILD=ON
    -P "${CMAKE_CURRENT_LIST_FILE}" COMMAND_ERROR_IS_FATAL ANY)
  file(READ "${sentinel}" host_summary)
  if(NOT host_summary STREQUAL "real job summary\n")
    message(FATAL_ERROR "Fixture wrote synthetic results into the job summary")
  endif()
  return()
endif()
unset(ENV{GITHUB_STEP_SUMMARY})
unset(ENV{GITHUB_SHA})
unset(ENV{GITHUB_RUN_ATTEMPT})
unset(ENV{GITHUB_ACTIONS})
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
  "-DCTEST_ENVIRONMENT=ISODUO_REPORT_FIXTURE=instrumented;ISODUO_REPORT_SYMBOLIZER=/path with spaces"
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
  RESULT_VARIABLE result)
if(result EQUAL 0 OR NOT EXISTS "${work}/results/first.xml"
    OR NOT EXISTS "${work}/results/retry.xml")
  message(FATAL_ERROR "Expected a failing first verdict and separate retry evidence")
endif()
file(READ "${work}/results/first.xml" first)
file(READ "${work}/results/retry.xml" retry)
file(READ "${work}/results/summary.md" failure_summary)
if(NOT first MATCHES "status=\"fail\"" OR NOT retry MATCHES "status=\"run\""
    OR NOT first MATCHES "Expected activation count 1, actual 0"
    OR first MATCHES "name=\"legacy\"" OR retry MATCHES "name=\"legacy\""
    OR NOT failure_summary MATCHES "Expected activation count 1, actual 0"
    OR NOT failure_summary MATCHES "Reproduce: `cmake -E env 'ISODUO_REPORT_FIXTURE=instrumented' 'ISODUO_REPORT_SYMBOLIZER=/path with spaces' ctest")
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
expect_rejection("Required CTest case missing from selection: Button.fixture"
  "-DCASE=legacy" "-DREQUIRED_CASES=Button.fixture")
file(APPEND "${work}/CTestTestfile.cmake"
  "add_test(skipped \"${CMAKE_COMMAND}\" -E false)\n"
  "set_tests_properties(skipped PROPERTIES SKIP_RETURN_CODE 1)\n")
expect_rejection("First CTest run failed" "-DCASE=skipped")

# A discovered test can carry the primary label without using the project
# registration helper.
file(APPEND "${work}/CTestTestfile.cmake"
  "set_tests_properties(legacy PROPERTIES LABELS linux_sanitizers)\n"
  "set_tests_properties(Button.fixture PROPERTIES LABELS primary_core)\n")
expect_rejection("Required CTest case missing from selection: Button.fixture"
  "-DLABEL=^linux_sanitizers$" "-DREQUIRED_LABEL=^primary_core$")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
  "-DREPORT_DIR=${work}/combined" "-DLABEL=^(primary_core|linux_sanitizers)$"
  "-DREQUIRED_LABEL=^primary_core$" "-DREQUIRED_CASES=legacy"
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${work}/combined/first.xml" combined)
if(NOT combined MATCHES "name=\"Button.fixture\"[^>]*status=\"run\"")
  message(FATAL_ERROR "Expected the independently registered primary case to run")
endif()

set(ENV{GITHUB_SHA} "ae53a686c9e8fddcf1d4b11483d275bb869ab6e3")
set(ENV{GITHUB_RUN_ATTEMPT} "1")
set(stamp "${work}/source-revision.txt")
file(WRITE "${stamp}" "commit=1c0e2f30d7540d47ba54d8821f993fdbe1658132\ndirty=false\n")
expect_rejection("Stale or unclean build" "-DCASE=legacy")
file(REMOVE "${stamp}")
expect_rejection("Missing CTest build source revision" "-DCASE=legacy")
file(WRITE "${stamp}" "commit=$ENV{GITHUB_SHA}\n")
expect_rejection("Stale or unclean build" "-DCASE=legacy")
file(APPEND "${stamp}" "dirty=true\n")
expect_rejection("Stale or unclean build" "-DCASE=legacy")
file(WRITE "${stamp}" "commit=$ENV{GITHUB_SHA}\ndirty=false\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
  "-DREPORT_DIR=${work}/admitted" "-DCASE=legacy" "-DCONFIGURATION=fixture-release"
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${work}/admitted/summary.md" admitted_summary)
if(NOT admitted_summary MATCHES "CTest / fixture-release"
    OR NOT admitted_summary MATCHES "Revision: `$ENV{GITHUB_SHA}`"
    OR NOT admitted_summary MATCHES "Attempt: `1`")
  message(FATAL_ERROR "Expected the admitted build identity in the report")
endif()
unset(ENV{GITHUB_SHA})
unset(ENV{GITHUB_RUN_ATTEMPT})

# Supply controlled responses at the CTest process boundary. Seed a previous
# successful result so a missing new result cannot reuse it.
file(WRITE "${work}/ctest-response.cmake" [=[
cmake_minimum_required(VERSION 3.25)

foreach(index RANGE 0 ${CMAKE_ARGC})
  if(CMAKE_ARGV${index} STREQUAL "--show-only=json-v1")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo [[{"tests":[{"name":"legacy"}]}]])
    return()
  endif()
  if(CMAKE_ARGV${index} STREQUAL "--output-junit" AND "$ENV{INCOMPLETE_RESULT}")
    math(EXPR path_index "${index} + 1")
    file(WRITE "${CMAKE_ARGV${path_index}}" [[<testsuite><testcase name="legacy" status="run">]])
  endif()
endforeach()
]=])
file(WRITE "${work}/report-with-ctest-response.cmake"
  "set(CMAKE_CTEST_COMMAND \"${CMAKE_COMMAND};-P;${work}/ctest-response.cmake;--\")\n"
  "include(\"${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake\")\n")
function(expect_bad_result expected)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
    "-DREPORT_DIR=${work}/bad-result" "-DCASE=legacy"
    -P "${work}/report-with-ctest-response.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(result EQUAL 0 OR NOT "${output}${errors}" MATCHES "${expected}"
      OR EXISTS "${work}/bad-result/summary.md")
    message(FATAL_ERROR "Expected no admitted report / ${expected}: ${output}${errors}")
  endif()
endfunction()
file(MAKE_DIRECTORY "${work}/bad-result")
file(COPY "${work}/admitted/first.xml" DESTINATION "${work}/bad-result")
unset(ENV{INCOMPLETE_RESULT})
expect_bad_result("Missing first CTest result")
set(ENV{INCOMPLETE_RESULT} "ON")
expect_bad_result("Incomplete first CTest result")
unset(ENV{INCOMPLETE_RESULT})

file(APPEND "${work}/CTestTestfile.cmake" "add_test(legacy \"${CMAKE_COMMAND}\" -E true)\n")
expect_rejection("Duplicate CTest name" "-DCASE=Button.fixture")
