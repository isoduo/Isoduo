cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/check_shard_inventory.cmake")
find_package(Git REQUIRED)
string(RANDOM LENGTH 10 suffix)
set(fixture "${BUILD_DIR}/analysis_fixture_${suffix}")
set(root "${fixture}/project")
file(MAKE_DIRECTORY "${root}/src/components")
file(COPY "${SOURCE_DIR}/.clang-tidy" DESTINATION "${root}")
set(header src/components/checkbox_state.hpp)
set(changed src/components/button.cpp)
file(WRITE "${root}/${header}" "int validName();\n")
file(WRITE "${root}/${changed}" "int button();\n")
file(WRITE "${root}/src/direct.cpp" "#include \"components/checkbox_state.hpp\"\n")
file(WRITE "${root}/src/bridge.hpp" "#include \"components/../components/checkbox_state.hpp\"\n")
file(WRITE "${root}/src/conditional.cpp" "#ifdef FEATURE\n#include \"bridge.hpp\"\n#endif\n")
file(WRITE "${root}/src/unrelated.cpp" "int unrelated();\n")

function(git)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -c user.name=Fixture -c user.email=test@example.invalid
    -c commit.gpgsign=false -c "core.hooksPath=${fixture}/no-hooks" -c core.autocrlf=false ${ARGN}
    WORKING_DIRECTORY "${root}" OUTPUT_VARIABLE sha OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
  set(sha "${sha}" PARENT_SCOPE)
endfunction()

git(init --quiet)
git(add .)
git(commit --quiet -m base)
git(rev-parse HEAD)
set(ENV{PREVIEW_BASE} "${sha}")
file(APPEND "${root}/${changed}" "int anotherButton();\n")
file(APPEND "${root}/${header}" "int anotherName();\n")
git(commit -am edit --quiet)
git(rev-parse HEAD)
set(ENV{PREVIEW_HEAD} "${sha}")
set(ENV{GITHUB_SHA} "${sha}")
set(ENV{GITHUB_EVENT_NAME} pull_request)
set(ENV{PREVIEW_PR} 7)
set(ENV{GITHUB_REPOSITORY} org/project)
set(ENV{GITHUB_RUN_ID} 900)
set(ENV{GITHUB_RUN_ATTEMPT} 2)
set(ENV{PREVIEW_FULL} false)
set(actions_summary "$ENV{GITHUB_STEP_SUMMARY}")
set(ENV{GITHUB_STEP_SUMMARY} "${fixture}/summary.md")

function(scan name feature)
  set(build "${fixture}/${name}")
  file(MAKE_DIRECTORY "${build}")
  set(entries "")
  foreach(path IN ITEMS "${changed}" src/direct.cpp src/conditional.cpp src/unrelated.cpp)
    list(APPEND entries
      "{\"directory\":\"${root}\",\"file\":\"${root}/${path}\",\"command\":\"clang++ -c \\\"${root}/${path}\\\"\"}")
  endforeach()
  # Only the second command for this input sees the transitive dependency.
  if(feature)
    list(APPEND entries
      "{\"directory\":\"${root}\",\"file\":\"${root}/src/conditional.cpp\",\"command\":\"clang++ -DFEATURE -c \\\"${root}/src/conditional.cpp\\\"\"}")
  endif()
  list(JOIN entries ",\n" database)
  if(name STREQUAL "partial")
    # One row names the wrong input. There is no reliable closure for it.
    string(REPLACE "-c \\\"${root}/src/conditional.cpp" "-c \\\"${root}/src/unrelated.cpp" database "${database}")
  endif()
  file(WRITE "${build}/compile_commands.json" "[${database}]")
  if(name STREQUAL "no-scanner")
    set(CLANG_SCAN_DEPS "")
  endif()
  if(DEFINED CLANG_SCAN_DEPS)
    set(scanner_option "-DCLANG_SCAN_DEPS=${CLANG_SCAN_DEPS}")
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
    ${scanner_option}
    "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${build}" -DISODUO_ANALYSIS_SHARDS=2 -DANALYSIS_PREVIEW=ON
    -P "${CMAKE_CURRENT_LIST_DIR}/identifier_naming.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  set(work "${build}/analysis/identifier_naming")
  if(name STREQUAL "diagnostic")
    if(result STREQUAL "0" OR NOT errors MATCHES "Required identifier_naming shard")
      message(FATAL_ERROR "The full failure did not reach CTest: ${output}${errors}")
    endif()
  elseif(NOT result STREQUAL "0")
    message(FATAL_ERROR "Unexpected full scan failure: ${output}${errors}")
  endif()
  check_shard_inventory("${work}/preview" 2 ${ARGN})
  set(report "${work}/preview/comparison.json" PARENT_SCOPE)
endfunction()

scan(enabled ON "${changed}" src/conditional.cpp src/direct.cpp)
scan(disabled OFF "${changed}" src/direct.cpp)

function(expect_full name fallback)
  scan("${name}" OFF "${changed}" src/conditional.cpp src/direct.cpp src/unrelated.cpp)
  file(READ "${report}" json)
  foreach(field IN ITEMS scope reason full_status preview_status comparison)
    string(JSON "${field}" GET "${json}" "${field}")
  endforeach()
  if(NOT scope STREQUAL "full" OR NOT reason STREQUAL fallback OR
     NOT full_status STREQUAL "passed" OR NOT preview_status STREQUAL "passed" OR
     NOT comparison STREQUAL "complete")
    message(FATAL_ERROR "Expected full coverage for ${name}: ${json}")
  endif()
endfunction()

set(ENV{PREVIEW_FULL} true)
expect_full(forced forced-full)
unset(ENV{PREVIEW_FULL})
expect_full(unknown-override override-unavailable)
set(ENV{PREVIEW_FULL} false)
expect_full(no-scanner incomplete-dependencies)
expect_full(partial incomplete-dependencies)

# Removing a header can change include resolution, even if the edited
# translation units all compile successfully.
file(WRITE "${root}/src/components/list_state.hpp" "int listSize();\n")
git(add .)
git(commit --quiet -m added)
git(rev-parse HEAD)
set(ENV{PREVIEW_BASE} "${sha}")
git(rm --quiet src/components/list_state.hpp)
file(APPEND "${root}/${changed}" "int moreButtons();\n")
git(commit -am removed --quiet)
git(rev-parse HEAD)
set(ENV{PREVIEW_HEAD} "${sha}")
set(ENV{GITHUB_SHA} "${sha}")
expect_full(removed removed-or-unmapped-input)

# The unselected file has a pre-existing violation. Introduce a second one
# through the header and require a real failure from both nested scans.
file(APPEND "${root}/src/unrelated.cpp" "int missed_name();\n")
git(commit -am baseline --quiet)
git(rev-parse HEAD)
set(ENV{PREVIEW_BASE} "${sha}")
file(APPEND "${root}/${header}" "int header_name();\n")
git(commit -am header --quiet)
git(rev-parse HEAD)
set(ENV{PREVIEW_HEAD} "${sha}")
set(ENV{GITHUB_SHA} "${sha}")
scan(diagnostic ON src/conditional.cpp src/direct.cpp)
if(NOT EXISTS "${report}")
  message(FATAL_ERROR "Missing diagnostic comparison after the full scan failed")
endif()
file(READ "${report}" json)
file(READ "${fixture}/diagnostic/analysis/identifier_naming/preview/plan.json" plan)
string(SHA256 expected "${plan}")
string(JSON fingerprint ERROR_VARIABLE missing GET "${json}" plan_digest)
string(JSON attempt GET "${plan}" request_id)
string(JSON pr GET "${plan}" pr)
string(JSON repository GET "${plan}" repository)
if(missing OR NOT fingerprint STREQUAL expected OR NOT attempt STREQUAL "900-2" OR
   NOT pr STREQUAL "7" OR NOT repository STREQUAL "org/project")
  message(FATAL_ERROR "The diagnostic scan did not identify the ordinary PR plan and attempt")
endif()
foreach(key IN ITEMS revision configuration category scope full_status preview_status comparison
                     full_diagnostics preview_diagnostics missed_diagnostics)
  string(JSON "${key}" GET "${json}" "${key}")
endforeach()
if(NOT revision STREQUAL sha OR NOT configuration STREQUAL "diagnostic" OR
   NOT category STREQUAL "identifier_naming" OR NOT scope STREQUAL "incremental" OR
   NOT full_status STREQUAL "failed" OR NOT preview_status STREQUAL "failed" OR
   NOT comparison STREQUAL "complete" OR
   NOT full_diagnostics MATCHES "header_name" OR NOT full_diagnostics MATCHES "missed_name" OR
   NOT preview_diagnostics MATCHES "checkbox_state.hpp.*header_name" OR
   preview_diagnostics MATCHES "missed_name" OR missed_diagnostics MATCHES "header_name" OR
   NOT missed_diagnostics MATCHES "unrelated.cpp.*missed_name")
  message(FATAL_ERROR "Incorrect header diagnostic comparison: ${json}")
endif()
file(MAKE_DIRECTORY "${BUILD_DIR}/analysis/fixtures")
file(COPY_FILE "${report}" "${BUILD_DIR}/analysis/fixtures/changed-header.json")
string(JSON caught GET "${preview_diagnostics}" 0)
string(JSON missed GET "${missed_diagnostics}" 0)
string(CONCAT proof "Changed-header fixture (expected failures)\n\n"
  "    Both scans: ${caught}\n    Full scan only: ${missed}\n")
message(STATUS "${proof}")
if(actions_summary)
  file(APPEND "${actions_summary}" "\n${proof}\n\n")
endif()
file(REMOVE_RECURSE "${fixture}")
