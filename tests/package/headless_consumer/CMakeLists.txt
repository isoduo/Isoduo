cmake_minimum_required(VERSION 3.25)
project(IsoduoHeadlessContract LANGUAGES CXX)

enable_testing()
add_subdirectory("${EXAMPLE}" example)
find_package(Isoduo REQUIRED COMPONENTS Testing AppearanceWeb)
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
