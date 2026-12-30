cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/ClipboardCandidate.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/StressReceipt.cmake")

# The Release job's entry point for the isolated clipboard suite. Never a
# CTest registration or part of an ordinary verification preset.
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../.." ROOT)
candidate_runner_identity(identity)
if(NOT identity OR NOT CMAKE_HOST_WIN32 OR NOT IS_ABSOLUTE "$ENV{RUNNER_TEMP}")
  message(FATAL_ERROR "Clipboard trial unavailable: expected an eligible Release dispatch on an isolated Windows runner")
endif()
file(TO_CMAKE_PATH "$ENV{RUNNER_TEMP}" temp)
lock_candidate_desktop()
set(dir "${temp}/clipboard-$ENV{GITHUB_RUN_ID}-$ENV{GITHUB_RUN_ATTEMPT}")
if(EXISTS "${dir}")
  message(FATAL_ERROR "Refusing to overwrite first-attempt evidence in ${dir}")
endif()
file(MAKE_DIRECTORY "${dir}")
message(STATUS "${identity}: 100 Web and 100 Material iterations, evidence in ${dir}")
execute_process(COMMAND "${CMAKE_COMMAND}" --preset windows-clang-cl-release -B "${dir}/build"
  WORKING_DIRECTORY "${ROOT}" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${dir}/build/source-revision.txt" stamp)
if(NOT stamp STREQUAL "commit=$ENV{GITHUB_SHA}\ndirty=false\n")
  message(FATAL_ERROR "Clipboard trial requires a clean build of the dispatch SHA")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${dir}/build" --parallel 2 --target isoduo_host_verify
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" "-DDESTINATION=${dir}/build" -P "${ROOT}/cmake/InstallMesa.cmake"
  COMMAND_ERROR_IS_FATAL ANY)

set(ENV{ISODUO_CLIPBOARD_TRIAL} "${identity}")
string(TIMESTAMP start "%s" UTC)
execute_process(COMMAND "${dir}/build/isoduo_host_verify.exe" --clipboard-only --repeat 100 --evidence "${dir}"
  WORKING_DIRECTORY "${dir}" TIMEOUT 900 RESULT_VARIABLE result
  OUTPUT_FILE "${dir}/stdout.log" ERROR_FILE "${dir}/stderr.log")
string(TIMESTAMP end "%s" UTC)
math(EXPR seconds "${end} - ${start}")
file(WRITE "${dir}/run.txt" "${identity}\nexit=${result}\nseconds=${seconds}\n")
set(rows "")
if(EXISTS "${dir}/clipboard.tsv")
  file(READ "${dir}/clipboard.tsv" rows)
endif()
clipboard_trial_result(problem "${identity}" "${result}" "${rows}")
if(problem)
  message(FATAL_ERROR "${identity}: ${problem}. See ${dir}")
endif()
write_stress_receipt("${dir}/receipt" clipboard_stress)
message(STATUS "${identity}: passed 200 iterations in ${seconds} seconds")
