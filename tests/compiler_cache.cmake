cmake_minimum_required(VERSION 3.25)

# Make each invocation cold, even when CTest reruns the fixture.
string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/compiler-cache-${suffix}")
file(MAKE_DIRECTORY "${root}")
file(WRITE "${root}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(CacheProbe LANGUAGES CXX)
include("${CACHE_MODULE}")
add_library(dependency OBJECT dependency.cpp)
add_executable(probe main.cpp)
isoduo_use_compiler_cache(probe)
enable_testing()
add_test(NAME value COMMAND probe "${EXPECTED}")
]=])
file(WRITE "${root}/dependency.cpp" "int dependency = 1;\n")
file(WRITE "${root}/main.cpp" [=[
#include "value.hpp"
int main(int count, char** args) {
    return count == 2 && args[1][0] == value ? 0 : 1;
}
]=])
file(WRITE "${root}/value.hpp" "constexpr char value = 'A';\n")
set(ENV{ISODUO_COMPILER_CACHE} "${root}/objects")
set(ENV{CCACHE_STATSLOG} "${root}/stats")

function(check_build name config expected outcome)
  file(WRITE "$ENV{CCACHE_STATSLOG}" "")
  execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja -S "${root}" -B "${root}/build"
    "-DCMAKE_CXX_COMPILER=${COMPILER}" "-DCMAKE_BUILD_TYPE=${config}"
    "-DCACHE_MODULE=${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/CompilerCache.cmake"
    "-DEXPECTED=${expected}" ${ARGN} COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${root}/build" --clean-first
    COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${root}/build"
    --no-tests=error --output-on-failure COMMAND_ERROR_IS_FATAL ANY)
  file(STRINGS "$ENV{CCACHE_STATSLOG}" counters REGEX "^(cache_miss|[a-z]+_cache_hit)$")
  message(STATUS "${name}: ${counters}")
  if(NOT counters MATCHES "^${outcome}$")
    message(FATAL_ERROR "${name} expected '${outcome}', got '${counters}'")
  endif()
endfunction()

check_build(cold Release A cache_miss)
check_build(warm Release A "(direct|preprocessed)_cache_hit")
file(WRITE "${root}/value.hpp" "constexpr char value = 'B';\n")
check_build(changed-header Release B cache_miss)
# Require independent configurations even when their generated flags coincide.
set(optimized "-DCMAKE_CXX_FLAGS_DEBUG=-O3 -DNDEBUG")
check_build(changed-config Debug B cache_miss "${optimized}")
# An instrumented build must never link objects compiled without instrumentation.
# Trapping checks need no sanitizer runtime on the runner.
set(instrumented "-DCMAKE_CXX_FLAGS=-fsanitize=undefined -fsanitize-undefined-trap-on-error")
check_build(instrumented Debug B cache_miss "${optimized}" "${instrumented}")
check_build(instrumented-warm Debug B "(direct|preprocessed)_cache_hit" "${optimized}" "${instrumented}")
check_build(uninstrumented Debug B "(direct|preprocessed)_cache_hit" "${optimized}" -DCMAKE_CXX_FLAGS=)
check_build(desktop Release B cache_miss -DISODUO_BUILD_DESKTOP=ON)
unset(ENV{ISODUO_COMPILER_CACHE})
check_build(uncached Release B "")
file(WRITE "${root}/blocked" "not a directory")
set(ENV{ISODUO_COMPILER_CACHE} "${root}/blocked")
check_build(unusable Release B "")
