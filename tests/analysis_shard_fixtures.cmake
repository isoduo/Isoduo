cmake_minimum_required(VERSION 3.25)

set(work "${BUILD_DIR}/analysis_shard_fixtures")
set(root "${work}/project")
file(MAKE_DIRECTORY "${root}/src" "${root}/tests" "${root}/examples/third_party")
file(COPY "${SOURCE_DIR}/.clang-tidy" DESTINATION "${root}")
set(entries)
foreach(path IN ITEMS src/a.cpp src/b.cpp src/c.cpp src/d.cpp tests/e.cpp examples/third_party/vendor.cpp)
  file(WRITE "${root}/${path}" "int example();\n")
  list(APPEND entries
    "{\"directory\":\"${root}\",\"file\":\"${path}\",\"command\":\"clang++ -std=c++20 -c ${path}\"}")
endforeach()
list(JOIN entries ",\n" database)
file(WRITE "${work}/compile_commands.json" "[${database}]")

execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
  "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}"
  -P "${CMAKE_CURRENT_LIST_DIR}/identifier_naming.cmake"
  COMMAND_ERROR_IS_FATAL ANY)

file(GLOB manifests "${work}/analysis/identifier_naming/*.txt")
list(LENGTH manifests count)
if(NOT count EQUAL 4)
  message(FATAL_ERROR "Expected four naming shards, got ${count}")
endif()
set(actual)
foreach(manifest IN LISTS manifests)
  file(STRINGS "${manifest}" inputs)
  if(NOT inputs)
    message(FATAL_ERROR "Empty shard ${manifest}")
  endif()
  list(APPEND actual ${inputs})
endforeach()
list(SORT actual)
if(NOT actual STREQUAL "src/a.cpp;src/b.cpp;src/c.cpp;src/d.cpp;tests/e.cpp")
  message(FATAL_ERROR "Expected each project input exactly once, got ${actual}")
endif()
