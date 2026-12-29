cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/VerificationRequest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/VerificationVerdict.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/UiaStressInventory.cmake")

# Invoked by a future advisory job after the existing release eligibility
# check succeeds. The job must own a disposable interactive Windows VM.
verification_request()
if(NOT WIN32 OR NOT actual STREQUAL "candidate" OR NOT ELIGIBLE_REVISION STREQUAL "$ENV{GITHUB_SHA}"
   OR NOT ISOLATED_DESKTOP)
  message(FATAL_ERROR "UIA stress requires eligible manual Release on main and a disposable desktop")
endif()
if(NOT IS_ABSOLUTE "${BUILD_DIR}"
   OR NOT IS_ABSOLUTE "${EVIDENCE_DIR}" OR EXISTS "${EVIDENCE_DIR}")
  message(FATAL_ERROR "UIA stress requires an absolute build path and a fresh absolute evidence directory")
endif()

function(require_plan_field type expected)
  string(JSON kind ERROR_VARIABLE error TYPE "${plan}" ${ARGN})
  string(JSON value ERROR_VARIABLE error GET "${plan}" ${ARGN})
  if(error OR NOT kind STREQUAL type OR NOT value STREQUAL expected)
    message(FATAL_ERROR "UIA stress requires a matching candidate trial plan (${ARGN})")
  endif()
endfunction()

file(READ "${PLAN}" plan)
check_identity(problem "${request}" "${plan}")
if(problem)
  message(FATAL_ERROR "UIA stress requires a matching candidate trial plan (${problem})")
endif()
set(revision "${ELIGIBLE_REVISION}")
string(JSON request_id GET "${request}" request_id)
require_plan_field(STRING "${revision}" archive_revision)
require_plan_field(STRING candidate classification)
require_plan_field(STRING release-candidate mode)
require_plan_field(STRING release-dispatch reason)
set(configuration windows-clang-cl-release)
set(check "uia-stress@${configuration}")
require_plan_field(STRING uia-stress checks "${check}" id)
require_plan_field(STRING "${configuration}" checks "${check}" configuration)
require_plan_field(STRING windows checks "${check}" group)
require_plan_field(STRING windows checks "${check}" platform)
require_plan_field(STRING candidate-only checks "${check}" scope)
require_plan_field(STRING trial checks "${check}" status)
require_plan_field(BOOLEAN ON checks "${check}" proposed)
require_plan_field(BOOLEAN ON checks "${check}" actual)

file(STRINGS "${BUILD_DIR}/source-revision.txt" source)
file(STRINGS "${BUILD_DIR}/CMakeCache.txt" cache REGEX "^CMAKE_(BUILD_TYPE|CXX_COMPILER):")
if(NOT source STREQUAL "commit=${revision};dirty=false"
   OR NOT "CMAKE_BUILD_TYPE:STRING=Release" IN_LIST cache
   OR NOT cache MATCHES "CMAKE_CXX_COMPILER:[^=]+=[^;]*[/\\\\]clang-cl(\\.exe)?(;|$)")
  message(FATAL_ERROR "UIA stress needs a clean clang-cl Release build of ${revision}")
endif()
file(LOCK "$ENV{LOCALAPPDATA}/IsoduoCandidateDesktop.lock" GUARD PROCESS TIMEOUT 0
  RESULT_VARIABLE lock)
if(NOT lock STREQUAL "0" OR EXISTS "${EVIDENCE_DIR}")
  message(FATAL_ERROR "Candidate desktop or evidence directory is already in use")
endif()
file(MAKE_DIRECTORY "${EVIDENCE_DIR}")

foreach(appearance IN ITEMS web material)
  set(test "^uia_${appearance}$")
  execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}"
    -C Release -R "${test}" --show-only=json-v1
    OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
  string(JSON count LENGTH "${inventory}" tests)
  if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one full UIA test for ${appearance}")
  endif()
  string(JSON count LENGTH "${inventory}" tests 0 command)
  string(JSON client GET "${inventory}" tests 0 command 0)
  string(JSON host GET "${inventory}" tests 0 command 1)
  string(JSON argument GET "${inventory}" tests 0 command 2)
  if(NOT count EQUAL 3 OR NOT argument STREQUAL appearance
     OR NOT client MATCHES "/isoduo_uia_client\\.exe$" OR NOT host MATCHES "/isoduo_uia_host\\.exe$")
    message(FATAL_ERROR "CTest does not invoke the full UIA client for ${appearance}")
  endif()
  execute_process(COMMAND "${client}" "${host}" "${appearance}" --preflight
    WORKING_DIRECTORY "${BUILD_DIR}" TIMEOUT 30 RESULT_VARIABLE result
    OUTPUT_FILE "${EVIDENCE_DIR}/${appearance}-preflight.log"
    ERROR_FILE "${EVIDENCE_DIR}/${appearance}-preflight.log")
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "UIA infrastructure preflight did not pass for ${appearance} (${result})")
  endif()
endforeach()

set(results "${EVIDENCE_DIR}/iterations")
foreach(appearance IN ITEMS web material)
  foreach(iteration RANGE 1 20)
    set(directory "${results}/${appearance}-${iteration}")
    file(MAKE_DIRECTORY "${directory}/tmp")
    set(ENV{TEMP} "${directory}/tmp")
    set(ENV{TMP} "${directory}/tmp")
    file(WRITE "${directory}/started.txt" "${revision}\n${request_id}\n${configuration}\n${appearance}\n${iteration}\n")
    execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}"
      -C Release -j 1 -R "^uia_${appearance}$" --no-tests=error --timeout 120 --verbose
      --output-junit "${directory}/ctest.xml" RESULT_VARIABLE result
      OUTPUT_FILE "${directory}/ctest.log" ERROR_FILE "${directory}/ctest.log")
    if(result STREQUAL "0")
      validate_uia_stress_log("${directory}/ctest.log" "${appearance}")
      set(state passed)
    else()
      set(state "failed (${result})")
    endif()
    file(WRITE "${directory}/result.txt"
      "${revision}\n${request_id}\n${configuration}\n${appearance}\n${iteration}\n${state}\n")
    if(NOT state STREQUAL "passed")
      message(FATAL_ERROR "First-attempt UIA execution failed for ${appearance}/${iteration} (${result})")
    endif()
  endforeach()
endforeach()
validate_uia_stress("${results}" "${revision}" "${request_id}")
message(STATUS "UIA candidate trial passed all 40 first attempts for ${revision} (${request_id})")
