cmake_minimum_required(VERSION 3.25)
project(IsoduoHeadlessContract LANGUAGES CXX)

enable_testing()
add_subdirectory("${EXAMPLE}" example)
find_package(Isoduo REQUIRED COMPONENTS Testing AppearanceWeb AppearanceMaterial)
find_package(Threads REQUIRED)
add_executable(headless_lifecycle lifecycle.cpp)
target_link_libraries(headless_lifecycle PRIVATE Isoduo::Testing Isoduo::AppearanceWeb Threads::Threads)
add_test(NAME headless_lifecycle COMMAND headless_lifecycle)
add_executable(headless_semantics semantics.cpp)
target_link_libraries(headless_semantics PRIVATE Isoduo::Testing Isoduo::AppearanceWeb)
add_test(NAME headless_semantics COMMAND headless_semantics)

add_executable(headless_golden golden.cpp)
target_link_libraries(headless_golden PRIVATE Isoduo::Testing Isoduo::AppearanceWeb)
set(scene "${CMAKE_CURRENT_SOURCE_DIR}/reference")
file(SHA256 "${scene}/RobotoMono-Regular.ttf" font_hash)
if(NOT font_hash STREQUAL "af0bff7599c3df3831755c16e39b3c496df74b8c8d8a1161b14dc8461be17cb4")
  message(FATAL_ERROR "The reference scene font differs from its pinned source")
endif()
foreach(mode same shift resize focus missing corrupt)
  add_test(NAME headless_golden_${mode}
    COMMAND "${CMAKE_COMMAND}" "-DCONSUMER=$<TARGET_FILE:headless_golden>"
      "-DMODE=${mode}" "-DSCENE=${scene}" "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/golden/${mode}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/golden.cmake")
endforeach()

add_executable(headless_reviewed reviewed.cpp)
# Use the framework input seam for held presses and keyboard-driven slider motion.
target_include_directories(headless_reviewed PRIVATE ../../../src ../..)
target_link_libraries(headless_reviewed PRIVATE Isoduo::Testing Isoduo::AppearanceWeb Isoduo::AppearanceMaterial)
if(MSVC)
  target_compile_options(headless_reviewed PRIVATE /utf-8)
endif()
set(reviewed_font "${scene}/SourceHanSansTW-Regular.otf")
set(reviewed_license "${scene}/SourceHanSansTW-OFL.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${reviewed_font}" "${reviewed_license}")
file(SHA256 "${reviewed_font}" reviewed_font_hash)
file(SHA256 "${reviewed_license}" reviewed_license_hash)
if(NOT reviewed_font_hash STREQUAL "5034bc32aa64bc93ce673fe05752724bb31fc6757c6bc1d23e925052c54fd2ac"
   OR NOT reviewed_license_hash STREQUAL "fcac737e761ec63dbfbdce11030a1780161920d80315edba9c8beff1c2bac5a2")
  message(FATAL_ERROR "Source Han Sans TW fixture or license differs from its pinned source")
endif()
include(reviewed_matrix.cmake)
add_test(NAME headless_reviewed_matrix
  COMMAND "${CMAKE_COMMAND}" "-DSCENE=${scene}" -P "${CMAKE_CURRENT_SOURCE_DIR}/reviewed_matrix.cmake")
function(add_reviewed_test row mode)
  add_test(NAME "headless_reviewed_${row}_${mode}"
    COMMAND "${CMAKE_COMMAND}" "-DCONSUMER=$<TARGET_FILE:headless_reviewed>"
      "-DROW=${row}" "-DMODE=${mode}" "-DSCENE=${scene}"
      "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/reviewed/${row}-${mode}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/reviewed.cmake")
endfunction()
foreach(row IN LISTS required)
  add_reviewed_test("${row}" same)
endforeach()
add_reviewed_test(showcase-material-light-midpoint missing-indicator)
add_reviewed_test(showcase-material-light-midpoint displaced-text)
