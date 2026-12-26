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

# Exercise the same environment override as hosted runs, including the serial baseline.
foreach(limit IN ITEMS 1 0 5)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "ISODUO_ANALYSIS_SHARDS=${limit}"
    "${CMAKE_COMMAND}" "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
    "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}"
    -P "${CMAKE_CURRENT_LIST_DIR}/identifier_naming.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(limit EQUAL 1)
    if(NOT result STREQUAL "0")
      message(FATAL_ERROR "Expected serial analysis: ${output}${errors}")
    endif()
    check_inventory(identifier_naming 1 src/b.cpp tests/e.cpp)
  elseif(result STREQUAL "0" OR NOT errors MATCHES "ISODUO_ANALYSIS_SHARDS must be between 1 and 4")
    message(FATAL_ERROR "Expected rejection of limit ${limit}: ${output}${errors}")
  endif()
endforeach()

# Clang must see both commands for the same path. Only the second enables the
# first diagnostic. An independent file must still report its own diagnostic.
file(WRITE "${root}/src/a.cpp" "#ifdef CATALOG\nint bad_catalog();\n#endif\n")
file(WRITE "${root}/src/b.cpp" "int bad_other();\nclass Cache { static constexpr int capacity = 4; };\n")
file(WRITE "${work}/compile_commands.json" "[
  {\"directory\":\"${root}\",\"file\":\"src/a.cpp\",\"command\":\"clang++ -c \\\"${root}/src/a.cpp\\\"\"},
  {\"directory\":\"${root}\",\"file\":\"src/a.cpp\",\"command\":\"clang++ -DCATALOG -c \\\"${root}/src/a.cpp\\\"\"},
  {\"directory\":\"${root}\",\"file\":\"src/b.cpp\",\"command\":\"clang++ -c \\\"${root}/src/b.cpp\\\"\"},
  {\"directory\":\"${root}\",\"file\":\"src/c.cpp\",\"command\":\"clang++ -c \\\"${root}/src/c.cpp\\\"\"}]")
file(WRITE "${work}/summary.md" "")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
  "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}" -DISODUO_ANALYSIS_SHARDS=4
  -P "${CMAKE_CURRENT_LIST_DIR}/identifier_naming.cmake"
  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
check_inventory(identifier_naming 3 src/a.cpp src/b.cpp src/c.cpp)
file(READ "${work}/analysis/identifier_naming/Testing/Temporary/LastTest.log" log)
if(result STREQUAL "0" OR NOT log MATCHES "invalid case style for [^\n]* 'bad_catalog'"
    OR NOT log MATCHES "invalid case style for [^\n]* 'bad_other'"
    OR NOT log MATCHES "private static member requires a trailing underscore")
  message(FATAL_ERROR "Expected tidy and query diagnostics and a failed result: ${output}${errors}")
endif()
file(READ "${work}/summary.md" summary)
string(REGEX MATCHALL "failed" failures "${summary}")
list(LENGTH failures count)
if(NOT count EQUAL 2 OR NOT summary MATCHES "passed")
  message(FATAL_ERROR "Expected two failed shards and one pass in the Actions summary: ${summary}")
endif()

# A scheduler can return zero without executing every required test. Exercise
# the result decision with the first pass present and no usable second pass.
set(results "${work}/results")
file(MAKE_DIRECTORY "${results}")
file(WRITE "${results}/1.result" "passed")
foreach(outcome IN ITEMS missing cancelled skipped failed)
  if(outcome STREQUAL "missing")
    file(REMOVE "${results}/2.result")
  else()
    file(WRITE "${results}/2.result" "${outcome}")
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}" "-Dwork=${results}" -Dshards=2
    -Dcategory=identifier_naming "-DBUILD_DIR=${work}"
    -P "${CMAKE_CURRENT_LIST_DIR}/analysis_results.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(result STREQUAL "0" OR NOT errors MATCHES "Required identifier_naming shard 2: ${outcome}")
    message(FATAL_ERROR "Expected rejection of ${outcome} shard: ${output}${errors}")
  endif()
endforeach()
