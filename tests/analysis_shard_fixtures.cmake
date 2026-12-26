cmake_minimum_required(VERSION 3.25)

set(work "${BUILD_DIR}/analysis_shard_fixtures")
set(root "${work}/project")
set(ENV{GITHUB_STEP_SUMMARY} "${work}/summary.md")
file(MAKE_DIRECTORY "${root}/src" "${root}/tests" "${root}/examples/third_party")
file(COPY "${SOURCE_DIR}/.clang-tidy" DESTINATION "${root}")
foreach(path IN ITEMS src/a.cpp src/b.cpp src/c.cpp src/d.cpp tests/e.cpp examples/third_party/vendor.cpp)
  file(WRITE "${root}/${path}" "int example();\n")
endforeach()

function(run_analysis category limit)
  set(entries)
  foreach(path IN LISTS ARGN)
    list(APPEND entries
      "{\"directory\":\"${root}\",\"file\":\"${path}\",\"command\":\"clang++ -std=c++20 -c ${path}\"}")
  endforeach()
  list(JOIN entries ",\n" database)
  file(WRITE "${work}/compile_commands.json" "[${database}]")
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
    "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}" "-DISODUO_ANALYSIS_SHARDS=${limit}"
    -P "${CMAKE_CURRENT_LIST_DIR}/${category}.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Unexpected ${category} failure: ${output}${errors}")
  endif()
endfunction()

function(check_inventory category expected_count)
  file(GLOB manifests "${work}/analysis/${category}/*.txt")
  list(LENGTH manifests count)
  if(NOT count EQUAL expected_count)
    message(FATAL_ERROR "Expected ${expected_count} ${category} shards, got ${count}")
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
  if(NOT actual STREQUAL ARGN)
    message(FATAL_ERROR "Expected each input exactly once: ${ARGN}. Got ${actual}")
  endif()
endfunction()

run_analysis(identifier_naming 4 src/a.cpp src/b.cpp src/c.cpp src/d.cpp tests/e.cpp examples/third_party/vendor.cpp)
check_inventory(identifier_naming 4 src/a.cpp src/b.cpp src/c.cpp src/d.cpp tests/e.cpp)
run_analysis(identifier_naming 2 src/a.cpp src/b.cpp src/c.cpp)
check_inventory(identifier_naming 2 src/a.cpp src/b.cpp src/c.cpp)
run_analysis(exception_escape 4 tests/e.cpp src/b.cpp)
check_inventory(exception_escape 1 src/b.cpp)

# Clang must see both commands for the same path. Only the second enables the
# first diagnostic. An independent file must still report its own diagnostic.
file(WRITE "${root}/src/a.cpp" "#ifdef CATALOG\nint bad_catalog();\n#endif\n")
file(WRITE "${root}/src/b.cpp" "int bad_other();\n")
file(WRITE "${work}/compile_commands.json" "[
  {\"directory\":\"${root}\",\"file\":\"src/a.cpp\",\"command\":\"clang++ -c src/a.cpp\"},
  {\"directory\":\"${root}\",\"file\":\"src/a.cpp\",\"command\":\"clang++ -DCATALOG -c src/a.cpp\"},
  {\"directory\":\"${root}\",\"file\":\"src/b.cpp\",\"command\":\"clang++ -c src/b.cpp\"},
  {\"directory\":\"${root}\",\"file\":\"src/c.cpp\",\"command\":\"clang++ -c src/c.cpp\"}]")
file(WRITE "${work}/summary.md" "")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
  "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}" -DISODUO_ANALYSIS_SHARDS=4
  -P "${CMAKE_CURRENT_LIST_DIR}/identifier_naming.cmake"
  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
check_inventory(identifier_naming 3 src/a.cpp src/b.cpp src/c.cpp)
file(READ "${work}/analysis/identifier_naming/Testing/Temporary/LastTest.log" log)
if(result STREQUAL "0" OR NOT log MATCHES "invalid case style for [^\n]* 'bad_catalog'"
    OR NOT log MATCHES "invalid case style for [^\n]* 'bad_other'")
  message(FATAL_ERROR "Expected both shard diagnostics and a failed result: ${output}${errors}")
endif()
file(READ "${work}/summary.md" summary)
string(REGEX MATCHALL "failed" failures "${summary}")
list(LENGTH failures count)
if(NOT count EQUAL 2 OR NOT summary MATCHES "passed")
  message(FATAL_ERROR "Expected two failed shards and one pass in the Actions summary: ${summary}")
endif()
