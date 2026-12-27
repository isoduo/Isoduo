cmake_minimum_required(VERSION 3.25)
set(root "${CMAKE_CURRENT_BINARY_DIR}/text-cache-test")
file(REMOVE_RECURSE "${root}")
file(MAKE_DIRECTORY "${root}/src")
set(ENV{GITHUB_STEP_SUMMARY} "${root}/usage.md")
# Two native static targets exercise the same build and link path without
# compiling the full vendored sources inside each CTest invocation.
file(WRITE "${root}/src/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(CacheFixture LANGUAGES C CXX)
add_library(freetype STATIC first.c)
add_library(harfbuzz STATIC second.cpp)
add_executable(isoduo_desktop main.cpp)
target_link_libraries(isoduo_desktop PRIVATE harfbuzz freetype)
include("${MODULE}")
enable_testing()
add_test(NAME linked COMMAND isoduo_desktop)
]=])
file(WRITE "${root}/src/first.c" "int first(void) { return 14; }\n")
file(WRITE "${root}/src/second.cpp" "extern \"C\" int first();\nint second() { return first() * 3; }\n")
file(WRITE "${root}/src/main.cpp" "int second();\nint main() { return second() != 42; }\n")

function(check_build case expected)
  set(dir "${root}/${case}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -S "${root}/src" -B "${dir}" -G Ninja
    "-DCMAKE_C_COMPILER=${CC}" "-DCMAKE_CXX_COMPILER=${CXX}"
    "-DMODULE=${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/TextCache.cmake"
    "-DISODUO_TEXT_CACHE=${root}/cache" -DCMAKE_BUILD_TYPE=Release
    -Dfreetype_SHA256=first -Dharfbuzz_SHA256=second ${ARGN}
    COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${dir}" --target isoduo_desktop
    RESULT_VARIABLE result OUTPUT_VARIABLE build ERROR_VARIABLE error)
  if(result OR NOT build MATCHES "Text dependencies cache: ${expected}")
    message(FATAL_ERROR "${case}: expected ${expected}, got ${build}${error}")
  endif()
  execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${dir}" --no-tests=error
    --output-on-failure COMMAND_ERROR_IS_FATAL ANY)
endfunction()

check_build(cold miss)
# Force any attempted recompilation on a hit to fail. Real builds check
# the vendored bytes against the manifest before reaching the cache.
file(WRITE "${root}/src/first.c" "#error recompiled on hit\n")
check_build(warm hit)

file(WRITE "${root}/src/first.c" "int first(void) { return 14; }\n")
file(GLOB cached "${root}/cache/*/freetype-1.*")
file(WRITE "${cached}" "damaged object")
check_build(damaged invalid)
check_build(repaired hit)
check_build(upgrade miss -Dharfbuzz_SHA256=updated)
check_build(debug miss -DCMAKE_BUILD_TYPE=Debug)
check_build(changed_flags miss -DCMAKE_C_FLAGS=-DNEW_OPTION)
