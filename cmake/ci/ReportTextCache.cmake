cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/ReportReuse.cmake")
if(NOT STATE STREQUAL "hit")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DCACHE=${CACHE}" "-DBUILD=${BUILD}"
    "-DKEY=${KEY}" "-DEXT=${EXT}" -DMODE=save -P "${CMAKE_CURRENT_LIST_DIR}/TextObjects.cmake"
    RESULT_VARIABLE result)
  if(result)
    message(STATUS "Cannot save text dependencies. Continuing with local build.")
  endif()
endif()
report_reuse("Text dependencies" "${STATE}" "${START}")
