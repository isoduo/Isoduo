cmake_minimum_required(VERSION 3.25)

# Make each invocation cold, even when CTest reruns the fixture.
set(root "${CMAKE_CURRENT_BINARY_DIR}/compiler-cache-test")
file(REMOVE_RECURSE "${root}")
file(MAKE_DIRECTORY "${root}")
file(WRITE "${root}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(CacheProbe LANGUAGES CXX)
include("${CACHE_MODULE}" OPTIONAL)
add_executable(probe main.cpp)
enable_testing()
add_test(NAME value COMMAND probe "${EXPECTED}")
]=])
file(WRITE "${root}/main.cpp" [=[
#include "value.hpp"
int main(int count, char** args) {
    return count == 2 && args[1][0] == value ? 0 : 1;
}
]=])
file(WRITE "${root}/value.hpp" "constexpr char value = 'A';\n")
set(ENV{ISODUO_COMPILER_CACHE} "${root}/objects")
set(ENV{CCACHE_STATSLOG} "${root}/stats")

function(check_build name config expected)
  file(WRITE "$ENV{CCACHE_STATSLOG}" "")
  execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja -S "${root}" -B "${root}/build"
    "-DCMAKE_CXX_COMPILER=${COMPILER}" "-DCMAKE_BUILD_TYPE=${config}"
    "-DCACHE_MODULE=${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/CompilerCache.cmake"
    "-DEXPECTED=${expected}" COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${root}/build" --clean-first
    COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${root}/build"
    --no-tests=error --output-on-failure COMMAND_ERROR_IS_FATAL ANY)
  file(STRINGS "$ENV{CCACHE_STATSLOG}" counters REGEX "^(cache_miss|[a-z]+_cache_hit)$")
  message(STATUS "${name}: ${counters}")
  set(results "${results};${counters}" PARENT_SCOPE)
endfunction()

check_build(cold Release A)
check_build(warm Release A)
if(NOT results MATCHES "^;cache_miss;(direct|preprocessed)_cache_hit$")
  message(FATAL_ERROR "Expected a cold miss and a compatible warm hit, got '${results}'")
endif()
