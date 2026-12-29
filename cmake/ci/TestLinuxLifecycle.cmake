cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED BUILD_DIR OR BUILD_DIR STREQUAL "")
  message(FATAL_ERROR "Set BUILD_DIR to the Linux desktop build")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE)

# Run fresh tests, then check individual outcomes. CTest can return zero
# when a display was unavailable or a registration disappeared.
set(report "${BUILD_DIR}/linux-lifecycle.xml")
file(REMOVE "${report}")

if(DEFINED ENV{GITHUB_ACTIONS} OR DEFINED ENV{GITHUB_SHA} OR
    DEFINED ENV{GITHUB_RUN_ID} OR DEFINED ENV{GITHUB_RUN_ATTEMPT})
  string(LENGTH "$ENV{GITHUB_SHA}" sha_length)
  if(NOT sha_length EQUAL 40 OR NOT "$ENV{GITHUB_SHA}" MATCHES "^[0-9a-f]+$" OR
      NOT "$ENV{GITHUB_RUN_ID}" MATCHES "^[1-9][0-9]*$" OR
      NOT "$ENV{GITHUB_RUN_ATTEMPT}" MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "Expected a GitHub commit, run ID and run attempt")
  endif()
  include("${CMAKE_CURRENT_LIST_DIR}/LinuxDesktopBuild.cmake")
  require_linux_desktop_build("${BUILD_DIR}" "${PRESET}")
  file(READ "${BUILD_DIR}/source-revision.txt" revision)
  if(NOT revision STREQUAL "commit=$ENV{GITHUB_SHA}\ndirty=false\n")
    message(FATAL_ERROR "Expected a clean build at $ENV{GITHUB_SHA}")
  endif()
  file(READ "${BUILD_DIR}/github-build-run.txt" run)
  if(NOT run STREQUAL "run=$ENV{GITHUB_RUN_ID}\nattempt=$ENV{GITHUB_RUN_ATTEMPT}\n")
    message(FATAL_ERROR "Expected a build from GitHub run $ENV{GITHUB_RUN_ID} attempt $ENV{GITHUB_RUN_ATTEMPT}")
  endif()
  message(STATUS "Linux lifecycle trial ${PRESET} at $ENV{GITHUB_SHA} (run $ENV{GITHUB_RUN_ID}, attempt $ENV{GITHUB_RUN_ATTEMPT})")
endif()

execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" --no-tests=error
  -L "^linux_lifecycle$" -j1 --verbose --output-junit linux-lifecycle.xml
  RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Linux lifecycle trial failed (${result})")
endif()
file(READ "${report}" xml)
string(REGEX MATCHALL "<testcase [^>]*>" cases "${xml}")
foreach(backend IN ITEMS x11 wayland)
  foreach(mode IN ITEMS close program wrapper session)
    set(name "linux_lifecycle_${backend}_${mode}")
    set(found "${cases}")
    list(FILTER found INCLUDE REGEX " name=\"${name}\"")
    list(LENGTH found count)
    if(NOT count EQUAL 1 OR NOT found MATCHES " status=\"run\"")
      message(FATAL_ERROR "Expected one completed ${name}, got '${found}'")
    endif()
  endforeach()
endforeach()
