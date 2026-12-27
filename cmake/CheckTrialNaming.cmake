cmake_minimum_required(VERSION 3.25)

get_filename_component(sourceDir "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)
set(buildDir "${sourceDir}/build/Release")
set(identityFile "${buildDir}/uia-naming-identity.txt")

execute_process(COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${sourceDir}"
  "-DBUILD_DIR=${buildDir}" "-DOUTPUT_FILE=${identityFile}" -DHOSTED=ON
  -P "${CMAKE_CURRENT_LIST_DIR}/NamingCoverage.cmake" RESULT_VARIABLE identified)
find_program(gh gh)
if(identified EQUAL 0 AND gh AND DEFINED ENV{GH_TOKEN})
  file(STRINGS "${identityFile}" identity)
  execute_process(COMMAND "${gh}" api --method GET
    "repos/$ENV{GITHUB_REPOSITORY}/actions/artifacts"
    -f "name=windows-release-naming-${identity}" -f "per_page=3"
    --jq ".artifacts[] | select(.expired == false) | .workflow_run.id"
    TIMEOUT 15 RESULT_VARIABLE listed OUTPUT_VARIABLE renderRuns)
  if(listed EQUAL 0)
    string(REGEX MATCHALL "[0-9]+" renderRuns "${renderRuns}")
    foreach(run IN LISTS renderRuns)
      execute_process(COMMAND "${gh}" api
        "repos/$ENV{GITHUB_REPOSITORY}/actions/runs/${run}"
        --jq "select(.status == \"in_progress\" or .conclusion == \"success\") | .path"
        TIMEOUT 15 RESULT_VARIABLE inspected OUTPUT_VARIABLE workflow OUTPUT_STRIP_TRAILING_WHITESPACE)
      # Render is a reusable job of Core on pull requests.
      if(inspected EQUAL 0 AND (workflow STREQUAL ".github/workflows/render.yml" OR
         ("$ENV{GITHUB_EVENT_NAME}" STREQUAL "pull_request" AND workflow STREQUAL ".github/workflows/core.yml")))
        message(STATUS "Render run ${run} owns naming analysis for both VK02 without the loader and UIA trial (Windows clang-cl Release desktop).")
        if(DEFINED ENV{GITHUB_STEP_SUMMARY})
          file(APPEND "$ENV{GITHUB_STEP_SUMMARY}"
            "Naming analysis for Windows clang-cl Release desktop (UIA trial and VK02 without the loader) is assigned to [Render run ${run}]($ENV{GITHUB_SERVER_URL}/$ENV{GITHUB_REPOSITORY}/actions/runs/${run}).\n")
        endif()
        return()
      endif()
    endforeach()
  endif()
endif()

message(STATUS "No matching Render naming coverage found. Running the UIA trial naming checks.")
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --preset windows-clang-cl-release
  -R "^identifier_naming" WORKING_DIRECTORY "${sourceDir}" COMMAND_ERROR_IS_FATAL ANY)
