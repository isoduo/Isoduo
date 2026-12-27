cmake_minimum_required(VERSION 3.25)

if(NOT IS_DIRECTORY "${DESTINATION}" OR "$ENV{RUNNER_TEMP}" STREQUAL "" OR
   "$ENV{MESA_URL}" STREQUAL "" OR "$ENV{MESA_SHA256}" STREQUAL "")
  message(FATAL_ERROR "Set DESTINATION to the build directory and provide RUNNER_TEMP, MESA_URL and MESA_SHA256")
endif()

set(work "$ENV{RUNNER_TEMP}/isoduo-mesa")
file(MAKE_DIRECTORY "${work}")
set(archive "${work}/mesa.7z")
include("${CMAKE_CURRENT_LIST_DIR}/ci/VerifiedDownload.cmake")
verified_download("$ENV{MESA_URL}" "${archive}" "$ENV{MESA_SHA256}" 4)

file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${work}"
     PATTERNS "x64/opengl32.dll" "x64/libgallium_wgl.dll" "x64/vulkan_lvp.dll" "x64/lvp_icd.x86_64.json")
file(COPY "${work}/x64/opengl32.dll" "${work}/x64/libgallium_wgl.dll"
     "${work}/x64/vulkan_lvp.dll" "${work}/x64/lvp_icd.x86_64.json" DESTINATION "${DESTINATION}")
