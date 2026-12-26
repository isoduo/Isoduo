cmake_minimum_required(VERSION 3.25)

file(TO_CMAKE_PATH "$ENV{RUNNER_TEMP}" temp)
file(APPEND "$ENV{GITHUB_ENV}" "ISODUO_TOOL_CACHE=${temp}/isoduo-tools\n")
# Without an image identity we cannot identify the system headers.
if(NOT "$ENV{ImageOS}" STREQUAL "" AND NOT "$ENV{ImageVersion}" STREQUAL "")
  file(APPEND "$ENV{GITHUB_ENV}" "ISODUO_TEXT_CACHE=${temp}/isoduo-text\n")
  file(APPEND "$ENV{GITHUB_OUTPUT}" "image=$ENV{ImageOS}-$ENV{ImageVersion}\n")
endif()
