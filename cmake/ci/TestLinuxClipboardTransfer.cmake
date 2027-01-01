cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED BUILD_DIR OR BUILD_DIR STREQUAL "")
  message(FATAL_ERROR "Set BUILD_DIR to the Linux desktop build")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE)
set(report "${BUILD_DIR}/linux-clipboard-transfer.xml")
file(REMOVE "${report}")

include("${CMAKE_CURRENT_LIST_DIR}/JUnitCases.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/LinuxDesktopBuild.cmake")
require_linux_desktop_trial_build("${BUILD_DIR}" "${PRESET}")

execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" --no-tests=error
  -L "^linux_clipboard_transfer$" -j1 --verbose --output-junit linux-clipboard-transfer.xml
  RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Linux clipboard transfers failed (${result})")
endif()

file(READ "${report}" xml)
string(REGEX MATCHALL "<testcase [^>]*>" cases "${xml}")
foreach(backend IN ITEMS x11 wayland)
  foreach(scenario IN ITEMS plain rich text-only large truncated)
    set(name "linux_clipboard_transfer_${backend}_${scenario}")
    junit_case_completed("${cases}" "${name}" found completed)
    if(NOT completed)
      file(REMOVE "${report}")
      message(FATAL_ERROR "Expected one completed ${name}, got '${found}'")
    endif()
  endforeach()
endforeach()
