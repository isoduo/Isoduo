include("${CMAKE_CURRENT_LIST_DIR}/BuildStamp.cmake")

function(require_linux_desktop_build build preset)
  if(preset STREQUAL "linux-clang-release")
    set(compiler Clang)
  elseif(preset STREQUAL "linux-gcc-release")
    set(compiler GNU)
  else()
    message(FATAL_ERROR "Expected a Linux Release desktop preset")
  endif()

  file(STRINGS "${build}/package-identity-Release.txt" identity)
  if(NOT identity MATCHES "(^|;)platform=Linux-" OR NOT "compiler=${compiler}" IN_LIST identity
      OR NOT "configuration=Release" IN_LIST identity OR NOT "desktop=ON" IN_LIST identity)
    message(FATAL_ERROR "Wrong build for ${preset}")
  endif()
endfunction()

# Local calls may use an existing build without GitHub metadata.
function(require_linux_desktop_trial_build build preset)
  if(DEFINED ENV{GITHUB_ACTIONS} OR DEFINED ENV{GITHUB_SHA} OR
      DEFINED ENV{GITHUB_RUN_ID} OR DEFINED ENV{GITHUB_RUN_ATTEMPT})
    string(LENGTH "$ENV{GITHUB_SHA}" sha_length)
    if(NOT sha_length EQUAL 40 OR NOT "$ENV{GITHUB_SHA}" MATCHES "^[0-9a-f]+$" OR
        NOT "$ENV{GITHUB_RUN_ID}" MATCHES "^[1-9][0-9]*$" OR
        NOT "$ENV{GITHUB_RUN_ATTEMPT}" MATCHES "^[1-9][0-9]*$")
      message(FATAL_ERROR "Expected a GitHub commit, run ID and run attempt")
    endif()
    require_linux_desktop_build("${build}" "${preset}")
    file(READ "${build}/source-revision.txt" revision)
    is_clean_build_stamp("${revision}" "$ENV{GITHUB_SHA}" clean)
    if(NOT clean)
      message(FATAL_ERROR "Expected a clean build at $ENV{GITHUB_SHA}")
    endif()
    file(READ "${build}/github-build-run.txt" run)
    if(NOT run STREQUAL "run=$ENV{GITHUB_RUN_ID}\nattempt=$ENV{GITHUB_RUN_ATTEMPT}\n")
      message(FATAL_ERROR "Expected a build from GitHub run $ENV{GITHUB_RUN_ID} attempt $ENV{GITHUB_RUN_ATTEMPT}")
    endif()
    message(STATUS "Linux desktop trial ${preset} at $ENV{GITHUB_SHA} (run $ENV{GITHUB_RUN_ID}, attempt $ENV{GITHUB_RUN_ATTEMPT})")
  endif()
endfunction()
