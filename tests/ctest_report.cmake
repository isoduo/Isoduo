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
file(MAKE_DIRECTORY "${work}/negative")
foreach(stale testing_trace.pending testing_trace.txt)
  file(WRITE "${work}/negative/${stale}" "TRACE_PRIVATE_STALE")
endforeach()
expect_rejection("Stale or unclean build" "-DCASE=legacy")
if(EXISTS "${work}/negative/testing_trace.pending" OR EXISTS "${work}/negative/testing_trace.txt")
  message(FATAL_ERROR "Stale trace survived rejected build identity")
endif()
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

# Associate a synthetic trace only with the matching first result. The retry
# succeeds and must not receive a trace destination.
set(ENV{GITHUB_SHA} "ae53a686c9e8fddcf1d4b11483d275bb869ab6e3")
set(ENV{GITHUB_RUN_ATTEMPT} "2")
set(ENV{GITHUB_RUN_ID} "1234")
file(WRITE "${stamp}" "commit=$ENV{GITHUB_SHA}\ndirty=false\n")
file(WRITE "${work}/trace.cmake" [=[
if("$ENV{ISODUO_TEST_TRACE_PATH}" STREQUAL "")
  return()
endif()
set(token "$ENV{ISODUO_TEST_TRACE_TOKEN}")
set(payload "testing_trace ${token}\nisoduo-trace 1 0\n0 0 2 1 0 0 0\nend complete\n")
if(MODE STREQUAL "wrong-run")
  string(REPLACE "${token}" "old" payload "${payload}")
elseif(MODE STREQUAL "wrong-case")
  string(REPLACE "testing_trace" "other_case" payload "${payload}")
elseif(MODE STREQUAL "truncated")
  string(REPLACE "end complete\n" "" payload "${payload}")
elseif(MODE STREQUAL "invalid")
  string(REPLACE "0 0 2 1 0 0 0" "0 0 2 1 0 0 TRACE_PRIVATE" payload "${payload}")
elseif(MODE STREQUAL "oversized")
  string(REPEAT "TRACE_PRIVATE" 512 padding)
  string(APPEND payload "${padding}")
elseif(MODE STREQUAL "incomplete")
  string(REPLACE "end complete" "end incomplete" payload "${payload}")
endif()
file(WRITE "$ENV{ISODUO_TEST_TRACE_PATH}" "${payload}")
if(NOT MODE STREQUAL "missing-marker")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "isoduo-trace testing_trace ${token}")
endif()
message(FATAL_ERROR "Synthetic assertion failure")
]=])
foreach(mode valid incomplete wrong-run wrong-case truncated invalid oversized missing-marker)
  file(WRITE "${work}/CTestTestfile.cmake"
    "add_test(testing_trace \"${CMAKE_COMMAND}\" -DMODE=${mode} -P \"${work}/trace.cmake\")\n")
  set(trace_dir "${work}/trace-results")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
    "-DREPORT_DIR=${trace_dir}" "-DCASE=testing_trace" "-DCONFIGURATION=fixture-release"
    -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
    RESULT_VARIABLE result)
  if(result EQUAL 0)
    message(FATAL_ERROR "Trace handling lost the first failure / ${mode}")
  endif()
  file(READ "${trace_dir}/first.xml" first)
  file(READ "${trace_dir}/retry.xml" retry)
  file(READ "${trace_dir}/summary.md" summary)
  if(NOT first MATCHES "status=\"fail\"" OR NOT retry MATCHES "status=\"run\""
      OR retry MATCHES "isoduo-trace testing_trace"
      OR "${first}${summary}" MATCHES "TRACE_PRIVATE"
      OR EXISTS "${trace_dir}/testing_trace.pending")
    message(FATAL_ERROR "Incorrect trace attempt or unsafe output / ${mode}")
  endif()
  set(sidecar "${trace_dir}/testing_trace.txt")
  if(mode MATCHES "^(valid|incomplete)$")
    if(NOT EXISTS "${sidecar}" OR NOT summary MATCHES "testing_trace.txt")
      message(FATAL_ERROR "Missing matching trace / ${mode}")
    endif()
    file(READ "${sidecar}" trace)
    if(trace MATCHES "TRACE_PRIVATE" OR (mode STREQUAL "incomplete" AND NOT summary MATCHES "incomplete"))
      message(FATAL_ERROR "Incorrect trace contents or completeness / ${mode}")
    endif()
  elseif(EXISTS "${sidecar}" OR summary MATCHES "testing_trace.txt")
    message(FATAL_ERROR "Invalid or stale trace was published / ${mode}")
  endif()
  # A trace that should exist and does not is stated next to the case result.
  set(wrong-run "invalid")
  set(wrong-case "invalid")
  set(truncated "truncated")
  set(invalid "invalid")
  set(oversized "larger than 4096 bytes")
  set(missing-marker "no matching run marker")
  if(mode MATCHES "^(valid|incomplete)$")
    if(summary MATCHES "Synthetic trace: unavailable")
      message(FATAL_ERROR "Published trace also reported unavailable / ${mode}")
    endif()
  elseif(NOT summary MATCHES "testing_trace` / fail [^\n]*\n  - Synthetic trace: unavailable [(]${${mode}}[)]\n")
    message(FATAL_ERROR "Unreported trace problem / ${mode}:\n${summary}")
  endif()
endforeach()

# The note leaves the verdict alone: a passing case without a trace still passes.
file(WRITE "${work}/CTestTestfile.cmake" "add_test(testing_trace \"${CMAKE_COMMAND}\" -E true)\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${work}"
  "-DREPORT_DIR=${work}/trace-results" "-DCASE=testing_trace" "-DCONFIGURATION=fixture-release"
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
  RESULT_VARIABLE result)
file(READ "${work}/trace-results/summary.md" summary)
if(NOT result EQUAL 0 OR NOT summary MATCHES "Synthetic trace: unavailable [(]not written[)]")
  message(FATAL_ERROR "Expected a passing verdict and a missing trace note:\n${summary}")
endif()

# Package steps run several named tests, leave the shared install fixture to
# its own step, never repeat a package test and keep CTest's skip behavior.
# The installed consumer scenarios run inside one outer test, so their own
# JUnit files join its report.
unset(ENV{GITHUB_SHA})
unset(ENV{GITHUB_RUN_ATTEMPT})
unset(ENV{GITHUB_RUN_ID})
set(package "${work}/package")
file(REMOVE_RECURSE "${package}")
file(WRITE "${package}/consumer/CTestTestfile.cmake"
  "add_test(installed_golden \"${CMAKE_COMMAND}\" -E true)\n"
  "add_test(installed_keyboard \"${CMAKE_COMMAND}\" -P \"${package}/scenario.cmake\")\n")
file(WRITE "${package}/scenario.cmake"
  "message(FATAL_ERROR \"Expected focus on Save\")\n")
file(WRITE "${package}/contract.cmake" "
execute_process(COMMAND \"${CMAKE_CTEST_COMMAND}\" --test-dir \"${package}/consumer\"
  --output-junit \"${package}/nested-results/consumer.xml\" COMMAND_ERROR_IS_FATAL ANY)
")
file(WRITE "${package}/CTestTestfile.cmake"
  "add_test(install \"${CMAKE_COMMAND}\" -E false)\n"
  "add_test(contract \"${CMAKE_COMMAND}\" -P \"${package}/contract.cmake\")\n"
  "add_test(about \"${CMAKE_COMMAND}\" -E true)\n"
  "add_test(left_out \"${CMAKE_COMMAND}\" -E false)\n"
  "add_test(cross \"${CMAKE_COMMAND}\" -E echo \"SKIP: cross\")\n"
  "set_tests_properties(install PROPERTIES FIXTURES_SETUP package)\n"
  "set_tests_properties(contract PROPERTIES FIXTURES_REQUIRED package)\n"
  "set_tests_properties(cross PROPERTIES SKIP_REGULAR_EXPRESSION SKIP)\n")
file(MAKE_DIRECTORY "${package}/nested-results")
file(WRITE "${package}/nested-results/previous.xml" "<testsuite><testcase name=\"old\" status=\"fail\"></testcase></testsuite>\n")

function(package_report name out_result out_summary)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${package}"
    "-DREPORT_DIR=${package}/${name}" -DEXCLUDE_FIXTURE_SETUP=^package$
    -DRETRY=OFF -DALLOW_SKIP=ON ${ARGN}
    -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
  file(READ "${package}/${name}/summary.md" summary)
  if(EXISTS "${package}/${name}/retry.xml")
    message(FATAL_ERROR "A package test was repeated")
  endif()
  set(${out_result} "${result}" PARENT_SCOPE)
  set(${out_summary} "${summary}" PARENT_SCOPE)
endfunction()

package_report(passing result summary "-DTESTS=^(about|cross)$")
if(NOT result EQUAL 0 OR NOT summary MATCHES "`about` / run" OR NOT summary MATCHES "`cross` / notrun"
    OR summary MATCHES "`(install|contract|left_out)`")
  message(FATAL_ERROR "Expected the named tests only, with a tolerated skip: ${summary}")
endif()

package_report(failing result summary "-DTESTS=^(contract|left_out)$" -DEXCLUDE=^left_out$ -DNESTED_DIR=nested-results)
if(result EQUAL 0 OR summary MATCHES "`(install|left_out|old)`"
    OR NOT summary MATCHES "`contract` / fail"
    OR NOT summary MATCHES "`consumer: installed_golden` / run"
    OR NOT summary MATCHES "`consumer: installed_keyboard` / fail"
    OR NOT summary MATCHES "Expected focus on Save"
    OR NOT summary MATCHES "consumer\" --no-tests=error --output-on-failure -R '\\^installed_keyboard\\$'"
    OR NOT EXISTS "${package}/failing/nested-consumer.xml")
  message(FATAL_ERROR "Expected the failing nested scenario by name: ${summary}")
endif()

# A partial build repeats placeholders for programs it did not build.
file(WRITE "${package}/partial/CTestTestfile.cmake"
  "add_test(built \"${CMAKE_COMMAND}\" -E true)\n"
  "add_test(other_NOT_BUILT \"${CMAKE_COMMAND}\" -E false)\n"
  "add_test(other_NOT_BUILT \"${CMAKE_COMMAND}\" -E false)\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${package}/partial"
  "-DREPORT_DIR=${package}/partial/results" -DCASE=built
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake" COMMAND_ERROR_IS_FATAL ANY)

# Desktop steps pass their per-test limit through the report.
file(WRITE "${package}/slow/CTestTestfile.cmake"
  "add_test(slow \"${CMAKE_COMMAND}\" -E sleep 5)\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${package}/slow"
  "-DREPORT_DIR=${package}/slow/results" -DTIMEOUT=1 -DRETRY=OFF
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
  RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
file(READ "${package}/slow/results/summary.md" summary)
if(result EQUAL 0 OR NOT summary MATCHES "`slow` / fail" OR NOT summary MATCHES "--timeout 1 ")
  message(FATAL_ERROR "Expected the report to apply its time limit: ${summary}")
endif()

# Some steps keep the output of passing tests in the log.
file(WRITE "${package}/spoken/CTestTestfile.cmake"
  "add_test(spoken \"${CMAKE_COMMAND}\" -E echo exercised-path)\n"
  "add_test([=[odd \\ name]=] \"${CMAKE_COMMAND}\" -E true)\n")
foreach(verbose IN ITEMS ON OFF)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${package}/spoken"
    "-DREPORT_DIR=${package}/spoken/results" -DVERBOSE=${verbose} -DRETRY=OFF
    -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/RunCTestReport.cmake"
    OUTPUT_VARIABLE log COMMAND_ERROR_IS_FATAL ANY)
  # CTest prints the command too, so match the line the test itself wrote.
  string(REGEX MATCH "\n1: exercised-path" shown "${log}")
  if((verbose AND NOT shown) OR (NOT verbose AND shown))
    message(FATAL_ERROR "Unexpected output of a passing test with VERBOSE=${verbose}: ${log}")
  endif()
endforeach()

# A desktop step must publish a case report and never repeat a window test.
# Advisory DG03 writes its own JUnit file, and static analysis opens no window.
function(require_reports workflow from to)
  file(READ "${CMAKE_CURRENT_LIST_DIR}/../.github/workflows/${workflow}.yml" yaml)
  string(FIND "${yaml}" "\n  ${from}:" start)
  string(SUBSTRING "${yaml}" ${start} -1 job)
  if(to)
    string(FIND "${job}" "\n  ${to}:" end)
    string(SUBSTRING "${job}" 0 ${end} job)
  endif()
  string(REGEX MATCHALL "\n[^\n]*[ ;&]ctest( [^\n]*)?" direct "${job}")
  list(FILTER direct EXCLUDE REGEX "-R '\\^(windows_diagnostic_|identifier_naming)|-L '\\^static-analysis")
  string(REGEX MATCHALL "-DGROUP=" groups "${job}")
  string(REGEX MATCHALL "-DRETRY=OFF" single "${job}")
  list(LENGTH groups reported)
  list(LENGTH single unrepeated)
  if(start EQUAL -1 OR direct OR reported EQUAL 0 OR NOT reported EQUAL unrepeated)
    message(FATAL_ERROR "${workflow}.yml ${from}: unreported or repeated tests: ${direct} "
      "(${reported} reports, ${unrepeated} without retry)")
  endif()
endfunction()
require_reports(render render "")
require_reports(linux thread-sanitizer build)
require_reports(linux desktop coverage)

# Package steps publish through this report, and the installed consumer runs
# write the nested files it reads.
foreach(workflow IN ITEMS core linux)
  file(READ "${CMAKE_CURRENT_LIST_DIR}/../.github/workflows/${workflow}.yml" yaml)
  if(yaml MATCHES "run: ctest --preset [^\n]*(package|consumer_example)")
    message(FATAL_ERROR "${workflow}.yml runs a package step without a case report: ${CMAKE_MATCH_0}")
  endif()
endforeach()
file(READ "${CMAKE_CURRENT_LIST_DIR}/package/headless.cmake" headless)
foreach(consumer IN ITEMS headless-consumer assertion-consumer)
  string(FIND "${headless}" "--output-junit \"\${work}/nested-results/${consumer}.xml\"" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "The ${consumer} scenarios do not write a nested result")
  endif()
endforeach()
