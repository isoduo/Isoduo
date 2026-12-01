cmake_minimum_required(VERSION 3.25)

include("${CMAKE_CURRENT_LIST_DIR}/project_clang_tidy.cmake")
run_project_clang_tidy(readability-identifier-naming)

include("${CMAKE_CURRENT_LIST_DIR}/private_static_naming.cmake")
# clang-query retains every AST in a single invocation. Bound its memory use.
list(LENGTH sources count)
math(EXPR last "${count} - 1")
foreach(offset RANGE 0 ${last} 8)
  list(SUBLIST sources ${offset} 8 batch)
  find_private_static_naming_violations(violations "${projectHeaders}" "-p=${BUILD_DIR}" ${batch})
  if(violations)
    message(SEND_ERROR "${violations}")
  endif()
endforeach()
