cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/check_shard_inventory.cmake")

set(work "${BUILD_DIR}/cpp_diagnostics_fixtures")
set(root "${work}/project")
set(results "${work}/analysis/cpp_diagnostics")
file(MAKE_DIRECTORY "${root}/src" "${root}/examples/third_party")
file(COPY "${SOURCE_DIR}/.clang-tidy" DESTINATION "${root}")
set(ENV{GITHUB_STEP_SUMMARY} "${work}/summary.md")
# No revision plan is available for this fixture. The preview must reuse the
# full inventory and preserve the actual clang-tidy diagnostics.
set(ENV{GITHUB_EVENT_NAME} pull_request)
set(ENV{GITHUB_SHA} 1111111111111111111111111111111111111111)
unset(ENV{PREVIEW_FULL})

if(NOT CXX_COMPILER)
  set(CXX_COMPILER clang++)
endif()
set(flags "-std=c++20 -c")
if(CXX_MSVC_FRONTEND)
  set(flags "/std:c++20 /c")
endif()
set(entries)
foreach(path IN ITEMS src/memory.cpp src/slicing.cpp examples/third_party/vendor.cpp)
  list(APPEND entries
    "{\"directory\":\"${root}\",\"file\":\"${path}\",\"command\":\"\\\"${CXX_COMPILER}\\\" ${flags} ${path}\"}")
endforeach()
list(JOIN entries ",\n" database)
file(WRITE "${work}/compile_commands.json" "[${database}]")

set(memoryDeclaration "extern \"C\" void* memset(void*, int, decltype(sizeof(0)));\n")
set(badMemory "${memoryDeclaration}struct Object { virtual ~Object(); };\nvoid clear(Object& object) { memset(&object, 0, sizeof(object)); }\n")
set(slicingDeclaration "struct Base { virtual ~Base(); int value; };\nstruct Derived : Base { int extra; };\n")
file(WRITE "${root}/src/memory.cpp" "${memoryDeclaration}void clear(int& value) { memset(&value, 0, sizeof(value)); }\n")
file(WRITE "${root}/src/slicing.cpp" "${slicingDeclaration}Base const& view(Derived const& object) { return object; }\n")
file(WRITE "${root}/examples/third_party/vendor.cpp" "${badMemory}")

function(run_diagnostics)
  file(WRITE "${work}/summary.md" "")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DCLANG_TIDY=${CLANG_TIDY}"
    "-DSOURCE_DIR=${root}" "-DBUILD_DIR=${work}" -DISODUO_ANALYSIS_SHARDS=2 -DANALYSIS_PREVIEW=ON
    -P "${CMAKE_CURRENT_LIST_DIR}/cpp_diagnostics.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  check_shard_inventory("${results}" 2 src/memory.cpp src/slicing.cpp)
  return(PROPAGATE result output errors)
endfunction()

run_diagnostics()
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Expected compliant sources and an excluded vendor violation to pass:\n${output}${errors}")
endif()

# Retain a real success and omit its companion to exercise the required results decision.
file(REMOVE "${results}/2.result")
execute_process(COMMAND "${CMAKE_COMMAND}" "-Dwork=${results}" -Dshards=2
  -Dcategory=cpp_diagnostics "-DBUILD_DIR=${work}" -P "${CMAKE_CURRENT_LIST_DIR}/analysis_results.cmake"
  RESULT_VARIABLE missingResult ERROR_VARIABLE missingErrors)
if(missingResult STREQUAL "0" OR NOT missingErrors MATCHES "Required cpp_diagnostics shard 2: missing")
  message(FATAL_ERROR "Expected a missing shard to fail:\n${missingErrors}")
endif()

file(WRITE "${root}/src/memory.cpp" "${badMemory}")
file(WRITE "${root}/src/slicing.cpp" "${slicingDeclaration}Base copy(Derived const& object) { return object; }\n")
run_diagnostics()
if(result STREQUAL "0")
  message(FATAL_ERROR "Expected both violations to fail analysis:\n${output}${errors}")
endif()
file(READ "${results}/preview/comparison.json" comparison)
string(JSON status GET "${comparison}" full_status)
string(JSON diagnostics GET "${comparison}" full_diagnostics)
if(NOT status STREQUAL "failed"
    OR NOT diagnostics MATCHES "src/memory[.]cpp:[0-9]+:[0-9]+: error:.*\\[bugprone-undefined-memory-manipulation,-warnings-as-errors\\]"
    OR NOT diagnostics MATCHES "src/slicing[.]cpp:[0-9]+:[0-9]+: error:.*\\[cppcoreguidelines-slicing,-warnings-as-errors\\]")
  message(FATAL_ERROR "Expected both promoted diagnostics in the comparison:\n${comparison}")
endif()
file(READ "${work}/summary.md" summary)
if(NOT summary MATCHES "Shard 1 of 2[^\n]*failed" OR NOT summary MATCHES "Shard 2 of 2[^\n]*failed")
  message(FATAL_ERROR "Expected both failed shards in the Actions summary:\n${summary}")
endif()
