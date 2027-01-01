# Exercise the same discovered case in isolation. Keep the first report even
# when the clean rerun succeeds. Never change a checkout or a production source.
set(case Button.buttonActivatesOncePerPress)
set(command "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}" --no-tests=error
  -L "^primary_core$" -R "^Button[.]buttonActivatesOncePerPress$" --output-on-failure)
set(test "${src}/tests/button.cpp")
file(READ "${test}" original)
string(REPLACE "EXPECT_CALL(applies, Call()).Times(1);" "EXPECT_CALL(applies, Call()).Times(2);"
  negative "${original}")
if(original STREQUAL negative)
  message(FATAL_ERROR "Could not change the expected activation count")
endif()

function(run_button attempt)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${binary}" --target isoduo_button_tests
    COMMAND_ERROR_IS_FATAL ANY)
  set(xml "${work}/${attempt}.xml")
  execute_process(COMMAND ${command} --output-junit "${xml}" RESULT_VARIABLE result
    OUTPUT_VARIABLE log ERROR_VARIABLE log)
  file(READ "${xml}" report)
  if(NOT report MATCHES "tests=\"1\"" OR NOT report MATCHES "<testcase name=\"${case}\"" OR
     NOT report MATCHES "skipped=\"0\"")
    message(FATAL_ERROR "Expected exactly one executed case: ${report}")
  endif()
  if(attempt STREQUAL "negative")
    if(result EQUAL 0 OR NOT report MATCHES "failures=\"1\"" OR
       NOT report MATCHES "Expected: to be called twice" OR NOT report MATCHES "Actual: called once")
      message(FATAL_ERROR "Expected a failed GoogleMock expectation: ${log}${report}")
    endif()
  elseif(NOT result EQUAL 0 OR NOT report MATCHES "failures=\"0\"" OR
         NOT report MATCHES "1 test from 1 test suite ran")
    message(FATAL_ERROR "Single-case rerun failed: ${log}${report}")
  endif()
  message(STATUS "${attempt}: ${log}")
  set(exit_code "${result}" PARENT_SCOPE)
endfunction()

file(WRITE "${test}" "${negative}")
run_button(negative)
set(first_exit "${exit_code}")
file(WRITE "${test}" "${original}")
run_button(rerun)

# Map the first CTest exit status to the required Linux primary step, as
# Actions does. An unrelated invalid/missing report must not satisfy this check.
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/VerificationVerdict.cmake")
set(identity [["repository":"fixture","pr":"1","base":"","head":"","revision":"","request_id":"1-1","actual":"full"]])
string(CONCAT plan "{${identity}," [=[
  "mode":"full","reason":"button","archive_revision":"",
  "checks":{"primary_core@linux-clang-release-core":{
    "id":"primary_core","configuration":"linux-clang-release-core","status":"required",
    "scope":"ordinary","proposed":true,"actual":true,"reason":""}}}]=])
set(outcome success)
if(first_exit)
  set(outcome failure)
endif()
set(reports "[{${identity},\"archive_revision\":\"\",\"checks\":{\"primary_core@linux-clang-release-core\":\"${outcome}\"}}]")
verification_verdict("${plan}" "{${identity}}" "${reports}")
if(NOT verdict STREQUAL "failure" OR NOT summary MATCHES "primary_core .*required .*failure")
  message(FATAL_ERROR "Expected the failed primary case to fail verification: ${summary}")
endif()
message(STATUS "${summary}")
