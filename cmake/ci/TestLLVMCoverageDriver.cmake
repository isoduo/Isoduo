cmake_minimum_required(VERSION 3.25)
find_package(Git REQUIRED)

string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef token)
set(root "${FIXTURE_DIR}/${token}")
set(source "${root}/source")
set(build "${root}/build")
file(MAKE_DIRECTORY "${source}/src" "${source}/tests" "${source}/third_party")
file(MAKE_DIRECTORY "${root}/git-hooks")

function(fixture_git)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -c user.name=CoverageFixture
    -c user.email=coverage@example.invalid "-c" "core.hooksPath=${root}/git-hooks"
    ${ARGN} WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

fixture_git(init --quiet --template=)
fixture_git(commit -qm base --allow-empty)
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${source}"
  OUTPUT_VARIABLE base OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${source}/src/product.cpp" [=[
int result(bool positive) {
    if (positive) {
        return 1;
    }
    return 0;
}
]=])
file(WRITE "${source}/tests/case.cpp" [=[
int result(bool positive);
int vendor();
int generated();
int main(int argc, char**) { return result(argc > 1) + vendor() + generated() != (argc > 1); }
]=])
file(WRITE "${source}/third_party/vendor.cpp" "int vendor() { return 0; }\n")
file(WRITE "${source}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(CoverageFixture LANGUAGES CXX)
include("${MODULE_DIR}/../SourceRevision.cmake")
if(FIXTURE_INSTRUMENT)
  set(ISODUO_BUILD_TESTS ON)
  include("${MODULE_DIR}/CoverageOptions.cmake")
endif()
enable_testing()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated.cpp" "int generated() { return 0; }\n")
add_executable(probe src/product.cpp tests/case.cpp third_party/vendor.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated.cpp")
add_test(NAME positive COMMAND probe positive)
add_test(NAME negative COMMAND probe)
set_tests_properties(positive negative PROPERTIES LABELS primary_core)
if(DIVERT_PROFILE)
  set_tests_properties(negative PROPERTIES ENVIRONMENT
    "LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/outside-run.profraw")
endif()
if(SKIP_CASE)
  set_tests_properties(negative PROPERTIES SKIP_RETURN_CODE 0)
endif()
]=])
fixture_git(add -- .)
fixture_git(commit -qm head)
# Personal Git settings must not change which lines the policy sees.
fixture_git(config diff.noprefix true)
fixture_git(config diff.interHunkContext 20)
fixture_git(config color.diff always)
file(WRITE "${source}/.git/info/attributes" "*.cpp -diff\n")

function(build_fixture instrument divert_profile skip_case)
  execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja -S "${source}" -B "${build}"
    "-DMODULE_DIR=${MODULE_DIR}" "-DCMAKE_CXX_COMPILER=${CLANG}"
    "-DFIXTURE_INSTRUMENT=${instrument}" "-DDIVERT_PROFILE=${divert_profile}" "-DSKIP_CASE=${skip_case}"
    -DISODUO_LLVM_COVERAGE=ON
    -DCMAKE_BUILD_TYPE=Release COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --parallel 1
    COMMAND_ERROR_IS_FATAL ANY)
endfunction()

function(expect stage code pattern)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${source}"
    "-DBUILD_DIR=${build}" "-DREPORT_DIR=${root}/reports"
    "-DBASE=${base}" "-DSTAGE=${stage}" -DPARALLEL=2
    -P "${MODULE_DIR}/RunLLVMCoverage.cmake"
    RESULT_VARIABLE actual OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(NOT actual EQUAL code OR NOT "${output}${error}" MATCHES "${pattern}")
    message(FATAL_ERROR "Expected ${pattern} with exit ${code}; got ${actual}\n${output}\n${error}")
  endif()
endfunction()

# GitHub run identity belongs to the enclosing product build, not this fixture repository.
unset(ENV{GITHUB_ACTIONS})
unset(ENV{GITHUB_STEP_SUMMARY})
build_fixture(ON OFF OFF)
expect(enforce 0 "passed [(]6/6[)]")
file(GLOB_RECURSE profiles "${root}/reports/*.profraw")
list(LENGTH profiles profile_count)
file(GLOB lcov "${root}/reports/*/coverage.info")
file(READ "${lcov}" coverage)
if(NOT profile_count EQUAL 2 OR coverage MATCHES "SF:[^\n]*(/tests/|/third_party/|generated\\.cpp)"
    OR NOT coverage MATCHES "BRDA:" OR NOT coverage MATCHES "FNDA:")
  message(FATAL_ERROR "Expected distinct profiles and product-only coverage")
endif()

# A hosted baseline is copied from these totals.
file(GLOB summary "${root}/reports/*/summary.md")
file(READ "${summary}" totals)
if(NOT totals MATCHES "Product totals: lines [0-9]+/[0-9]+ [(][0-9]+[.][0-9]%[)], functions 1/1 [(]100[.]0%[)], branches 2/2 [(]100[.]0%[)]")
  message(FATAL_ERROR "Expected product totals in the summary:\n${totals}")
endif()

# Keep the complete run's profiles on disk throughout the negative runs.
build_fixture(ON ON OFF)
expect(baseline 1 "missing profile for negative")
expect(enforce 1 "missing profile for negative")

build_fixture(ON OFF ON)
expect(baseline 1 "required cases were skipped")

file(WRITE "${build}/source-revision.txt" "commit=${base}\ndirty=false\n")
expect(enforce 1 "stale build")
build_fixture(OFF OFF OFF)
expect(enforce 1 "missing profile for")
