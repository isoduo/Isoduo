cmake_minimum_required(VERSION 3.25)

# Run the complete preparation matrix through the same isolated desktop launcher
# as the lifecycle checks. Keep the existing renderer sweep job independent.
find_file(lavapipe_manifest NAMES lvp_icd.json lvp_icd.x86_64.json lvp_icd.aarch64.json
  PATHS /usr/share/vulkan/icd.d /usr/local/share/vulkan/icd.d NO_DEFAULT_PATH)
if(NOT lavapipe_manifest)
  message(FATAL_ERROR "Unavailable renderer capability: Mesa lavapipe ICD")
endif()

set(failures)
foreach(protocol IN ITEMS x11 wayland)
  foreach(renderer IN ITEMS opengl vulkan)
    foreach(mode IN ITEMS frames fault-sweep layout-retained)
      set(case "${protocol}/${renderer}/${mode}")
      message(STATUS "Running ${case} (Mesa software rendering)")
      execute_process(COMMAND "${BUILD_DIR}/isoduo_linux_session" "${protocol}" 240
        "${CMAKE_COMMAND}" -E env "VK_DRIVER_FILES=${lavapipe_manifest}"
        "${BUILD_DIR}/isoduo_linux_desktop_native" "${protocol}" "${mode}" --render-backend "${renderer}"
        RESULT_VARIABLE result TIMEOUT 250)
      if(result STREQUAL "0")
        message(STATUS "Passed ${case}")
      elseif(result STREQUAL "77")
        list(APPEND failures "${case}: unavailable session or renderer")
      else()
        list(APPEND failures "${case}: ${result}")
      endif()
    endforeach()
  endforeach()
endforeach()
if(failures)
  list(JOIN failures "\n  " summary)
  message(FATAL_ERROR "Incomplete Linux renderer session matrix:\n  ${summary}")
endif()
