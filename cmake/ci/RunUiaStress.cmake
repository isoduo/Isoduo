cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/VerificationPlan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/UiaStressInventory.cmake")

# Invoked by a future advisory job after the existing release eligibility
# check succeeds. The job must own a disposable interactive Windows VM.
is_commit_id(valid "${ELIGIBLE_REVISION}")
if(NOT WIN32 OR NOT valid OR NOT ELIGIBLE_REVISION STREQUAL "$ENV{GITHUB_SHA}"
   OR NOT "$ENV{GITHUB_WORKFLOW}" STREQUAL "Release"
   OR NOT "$ENV{GITHUB_EVENT_NAME}" STREQUAL "workflow_dispatch"
   OR NOT "$ENV{GITHUB_REF}" STREQUAL "refs/heads/main"
   OR NOT ISOLATED_DESKTOP)
  message(FATAL_ERROR "UIA stress requires eligible manual Release on main and a disposable desktop")
endif()
set(request "$ENV{GITHUB_RUN_ID}-$ENV{GITHUB_RUN_ATTEMPT}")
if(NOT request MATCHES "^[0-9]+-[0-9]+$" OR NOT IS_ABSOLUTE "${BUILD_DIR}"
   OR NOT IS_ABSOLUTE "${EVIDENCE_DIR}" OR EXISTS "${EVIDENCE_DIR}")
  message(FATAL_ERROR "UIA stress requires a run identity and a fresh absolute evidence directory")
endif()
file(READ "${PLAN}" plan)
foreach(field IN ITEMS revision archive_revision request_id classification actual)
  string(JSON "${field}" GET "${plan}" "${field}")
endforeach()
set(configuration windows-clang-cl-release)
string(JSON scope GET "${plan}" checks "uia-stress@${configuration}" scope)
string(JSON trial GET "${plan}" checks "uia-stress@${configuration}" status)
string(JSON selected GET "${plan}" checks "uia-stress@${configuration}" actual)
if(NOT revision STREQUAL ELIGIBLE_REVISION OR NOT archive_revision STREQUAL revision
   OR NOT request_id STREQUAL request OR NOT classification STREQUAL "candidate"
   OR NOT actual STREQUAL "candidate" OR NOT scope STREQUAL "candidate-only"
   OR NOT trial STREQUAL "trial" OR NOT selected)
  message(FATAL_ERROR "UIA stress requires a matching candidate trial plan")
endif()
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
    file(WRITE "${directory}/started.txt" "${revision}\n${request}\n${configuration}\n${appearance}\n${iteration}\n")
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
      "${revision}\n${request}\n${configuration}\n${appearance}\n${iteration}\n${state}\n")
    if(NOT state STREQUAL "passed")
      message(FATAL_ERROR "First-attempt UIA execution failed for ${appearance}/${iteration} (${result})")
    endif()
  endforeach()
endforeach()
validate_uia_stress("${results}" "${revision}" "${request}")
message(STATUS "UIA candidate trial passed all 40 first attempts for ${revision} (${request})")
