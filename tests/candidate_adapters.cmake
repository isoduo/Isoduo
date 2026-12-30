cmake_minimum_required(VERSION 3.25)

# Run both stress adapters as a candidate dispatch would, from a copy of the CI
# scripts with no project behind it. Nothing can configure, build or reach the
# desktop.
string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/candidate_adapters_${suffix}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci" DESTINATION "${root}/tree/cmake")
set(ci "${root}/tree/cmake/ci")
file(REMOVE "${ci}/StressPromotion.json")

# The adapters compare the checkout with the dispatch SHA.
find_package(Git REQUIRED)
foreach(command IN ITEMS "init;--quiet"
    "-c;user.name=Adapter Fixture;-c;user.email=fixture@example.invalid;-c;commit.gpgsign=false;-c;core.hooksPath=no-hooks;commit;--quiet;--allow-empty;-m;fixture")
  execute_process(COMMAND "${GIT_EXECUTABLE}" ${command} WORKING_DIRECTORY "${root}/tree"
    COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${root}/tree"
  OUTPUT_VARIABLE sha OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(ENV{GITHUB_REPOSITORY} owner/project)
set(ENV{GITHUB_SHA} "${sha}")
set(ENV{GITHUB_RUN_ID} 900)
set(ENV{GITHUB_RUN_ATTEMPT} 2)
set(ENV{GITHUB_WORKFLOW} Release)
set(ENV{GITHUB_EVENT_NAME} workflow_dispatch)
set(ENV{GITHUB_REF} refs/heads/main)
set(ENV{GITHUB_ACTIONS} true)
set(ENV{RUNNER_OS} Windows)
set(ENV{RUNNER_ENVIRONMENT} github-hosted)
set(ENV{RELEASE_DECISION} success)
foreach(name IN ITEMS VERIFY_PR VERIFY_BASE VERIFY_HEAD GITHUB_STEP_SUMMARY GITHUB_OUTPUT)
  unset(ENV{${name}})
endforeach()
set(ENV{LOCALAPPDATA} "${root}")

# A UIA build and plan which pass every check before the desktop lock.
file(WRITE "${root}/build/source-revision.txt" "commit=${sha}\ndirty=false\n")
file(WRITE "${root}/build/CMakeCache.txt"
  "CMAKE_BUILD_TYPE:STRING=Release\nCMAKE_CXX_COMPILER:STRING=C:/LLVM/bin/clang-cl.exe\n")
include("${ci}/VerificationPlan.cmake")
set(REVISION "${sha}")
set(REPOSITORY owner/project)
set(REQUEST_ID 900-2)
set(PLAN "${root}/plan.json")
set(classification candidate)
set(reason release-dispatch)
set(archive_revision "${sha}")
set(CANDIDATE_CHECKS uia-stress:windows:windows-clang-cl-release:trial)
verification_plan()

function(run name diagnostic temp)
  set(ENV{RUNNER_TEMP} "${temp}")
  execute_process(COMMAND "${CMAKE_COMMAND}" ${ARGN}
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors TIMEOUT 60)
  string(REGEX REPLACE "[ \t\r\n]+" " " errors "${errors}")
  file(GLOB_RECURSE receipts "${temp}/*/receipt/*.json")
  if(result STREQUAL "0" OR NOT errors MATCHES "${diagnostic}" OR receipts)
    message(SEND_ERROR "${name}: expected '${diagnostic}' and no receipt, got ${result}: ${errors} ${receipts}")
  endif()
endfunction()

# Both suites share one lock, so one machine cannot run them together.
file(LOCK "${root}/IsoduoCandidateDesktop.lock" GUARD PROCESS TIMEOUT 0 RESULT_VARIABLE locked)
if(NOT locked STREQUAL "0")
  message(FATAL_ERROR "Fixture could not take the candidate lock: ${locked}")
endif()
file(MAKE_DIRECTORY "${root}/held")
run("clipboard beside another suite" "already in use" "${root}/held" -P "${ci}/RunClipboardCandidate.cmake")
run("UIA beside another suite" "already in use" "${root}/held" "-DELIGIBLE_REVISION=${sha}"
  "-DPLAN=${PLAN}" "-DBUILD_DIR=${root}/build" "-DEVIDENCE_DIR=${root}/evidence"
  -DISOLATED_DESKTOP=ON -P "${ci}/RunUiaStress.cmake")
file(LOCK "${root}/IsoduoCandidateDesktop.lock" RELEASE)

foreach(adapter IN ITEMS RunClipboardCandidate RunUiaCandidate)
  foreach(decision IN ITEMS failure cancelled skipped "")
    set(ENV{RELEASE_DECISION} "${decision}")
    file(MAKE_DIRECTORY "${root}/${adapter}")
    run("${adapter} after ${decision}" "unavailable" "${root}/${adapter}" -P "${ci}/${adapter}.cmake")
    file(GLOB created "${root}/${adapter}/*")
    if(created)
      message(SEND_ERROR "${adapter}: ineligible dispatch wrote ${created}")
    endif()
  endforeach()
  set(ENV{RELEASE_DECISION} success)
  # An eligible dispatch whose build fails leaves no receipt.
  run("${adapter} without a build" "failed|execute_process" "${root}/${adapter}" -P "${ci}/${adapter}.cmake")
endforeach()
# A build which fails still leaves a table saying nothing ran.
set(table "${root}/RunUiaCandidate/uia-900-2/outcomes.tsv")
set(rows "")
if(EXISTS "${table}")
  file(READ "${table}" rows)
endif()
if(NOT rows MATCHES "\nweb\t0\tpreflight\tnot-started\n" OR
   NOT rows MATCHES "\nmaterial\t20\titeration\tnot-started\n" OR rows MATCHES "passed")
  message(SEND_ERROR "Expected an unstarted outcome table: ${rows}")
endif()
file(REMOVE_RECURSE "${root}")
