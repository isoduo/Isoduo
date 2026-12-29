cmake_minimum_required(VERSION 3.25)

include("${CMAKE_CURRENT_LIST_DIR}/project_clang_tidy.cmake")
run_project_clang_tidy("bugprone-undefined-memory-manipulation,cppcoreguidelines-slicing")
