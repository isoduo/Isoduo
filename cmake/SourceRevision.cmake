# Keep the two fields readable by the verification tools, including in source archives.
set(revision "unknown")
set(dirty "unknown")
if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
  execute_process(COMMAND git rev-parse --verify HEAD WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE result)
  if(result STREQUAL "0")
    execute_process(COMMAND git status --porcelain WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
      OUTPUT_VARIABLE changes OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE result)
    if(result STREQUAL "0")
      set(revision "${commit}")
      if(changes STREQUAL "")
        set(dirty "false")
      else()
        set(dirty "true")
      endif()
    endif()
  endif()
endif()
file(WRITE "${PROJECT_BINARY_DIR}/source-revision.txt" "commit=${revision}\ndirty=${dirty}\n")

# A retry at the same commit must configure its own build.
set(github_build_run "${PROJECT_BINARY_DIR}/github-build-run.txt")
if("$ENV{GITHUB_ACTIONS}" STREQUAL "true")
  file(WRITE "${github_build_run}" "run=$ENV{GITHUB_RUN_ID}\nattempt=$ENV{GITHUB_RUN_ATTEMPT}\n")
else()
  file(REMOVE "${github_build_run}")
endif()
