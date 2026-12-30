cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/CandidateDesktop.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/StressReceipt.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/UiaOutcomeTable.cmake")

# The Release job's entry point for RunUiaStress.cmake: build the dispatch SHA,
# write its candidate plan and run the suite once. Never a CTest registration.
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../.." ROOT)
candidate_runner_identity(identity)
if(NOT identity OR NOT CMAKE_HOST_WIN32 OR NOT IS_ABSOLUTE "$ENV{RUNNER_TEMP}")
  message(FATAL_ERROR "UIA trial unavailable: expected an eligible Release dispatch on an isolated Windows runner")
endif()
file(TO_CMAKE_PATH "$ENV{RUNNER_TEMP}" temp)
set(dir "${temp}/uia-$ENV{GITHUB_RUN_ID}-$ENV{GITHUB_RUN_ATTEMPT}")
if(EXISTS "${dir}")
  message(FATAL_ERROR "Refusing to overwrite first-attempt evidence in ${dir}")
endif()
file(MAKE_DIRECTORY "${dir}")
# Uploaded even if the build or preflight fails. RunUiaStress.cmake fills it.
uia_table_create("${dir}/outcomes.tsv")
execute_process(COMMAND "${CMAKE_COMMAND}" --preset windows-clang-cl-release -B "${dir}/build"
  WORKING_DIRECTORY "${ROOT}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${dir}/build" --parallel 2
  --target isoduo_uia_client isoduo_uia_host COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" "-DDESTINATION=${dir}/build" -P "${ROOT}/cmake/InstallMesa.cmake"
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" "-DROOT=${ROOT}" "-DEVENT=$ENV{GITHUB_EVENT_NAME}"
  "-DREVISION=$ENV{GITHUB_SHA}" "-DREPOSITORY=$ENV{GITHUB_REPOSITORY}"
  "-DREQUEST_ID=$ENV{GITHUB_RUN_ID}-$ENV{GITHUB_RUN_ATTEMPT}" "-DWORKFLOW=$ENV{GITHUB_WORKFLOW}"
  "-DREF=$ENV{GITHUB_REF}" "-DPLAN=${dir}/plan.json"
  -P "${CMAKE_CURRENT_LIST_DIR}/PreviewVerification.cmake" COMMAND_ERROR_IS_FATAL ANY)

execute_process(COMMAND "${CMAKE_COMMAND}" "-DELIGIBLE_REVISION=$ENV{GITHUB_SHA}" "-DPLAN=${dir}/plan.json"
  "-DBUILD_DIR=${dir}/build" "-DEVIDENCE_DIR=${dir}/evidence" -DISOLATED_DESKTOP=ON "-DTABLE=${dir}/outcomes.tsv"
  -P "${CMAKE_CURRENT_LIST_DIR}/RunUiaStress.cmake" RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "${identity}: UIA stress did not pass")
endif()
write_stress_receipt("${dir}/receipt" uia-stress)
message(STATUS "${identity}: passed 40 iterations")
