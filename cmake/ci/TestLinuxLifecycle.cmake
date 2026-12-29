cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED BUILD_DIR OR BUILD_DIR STREQUAL "")
  message(FATAL_ERROR "Set BUILD_DIR to the Linux desktop build")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE)

# Run fresh tests, then check individual outcomes. CTest can return zero
# when a display was unavailable or a registration disappeared.
set(report "${BUILD_DIR}/linux-lifecycle.xml")
file(REMOVE "${report}")

include("${CMAKE_CURRENT_LIST_DIR}/LinuxDesktopBuild.cmake")
require_linux_desktop_trial_build("${BUILD_DIR}" "${PRESET}")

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
