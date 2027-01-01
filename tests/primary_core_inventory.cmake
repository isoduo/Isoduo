cmake_minimum_required(VERSION 3.25)

function(read_inventory directory out)
  execute_process(
    COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${directory}" --show-only=json-v1 ${ARGN}
    OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
  set(${out} "${inventory}" PARENT_SCOPE)
endfunction()

function(read_names inventory out)
  string(JSON count LENGTH "${inventory}" tests)
  set(names)
  if(count GREATER 0)
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
      string(JSON name GET "${inventory}" tests ${index} name)
      list(APPEND names "${name}")
    endforeach()
  endif()
  list(SORT names)
  set(${out} "${names}" PARENT_SCOPE)
endfunction()

read_inventory("${BUILD_DIR}" original)
read_inventory("${BUILD_DIR}" primary -L "^primary_core$")
read_inventory("${BUILD_DIR}" remaining -LE "^primary_core$")
read_names("${original}" original_names)
read_names("${primary}" primary_names)
read_names("${remaining}" remaining_names)
foreach(required IN ITEMS components.labelsAssociateByTargetId Button.buttonActivatesOncePerPress)
  if(NOT required IN_LIST primary_names)
    message(FATAL_ERROR "Missing primary core case: ${required}")
  endif()
endforeach()

# The primary group contains executable behavior tests. When analysis tools are
# unavailable, these analysis checks are represented by skip executables.
set(analysis_checks identifier_naming empty_catch exception_escape cpp_diagnostics)
set(executable_tests)
string(JSON count LENGTH "${original}" tests)
math(EXPR last "${count} - 1")
foreach(index RANGE ${last})
  string(JSON name GET "${original}" tests ${index} name)
  string(JSON command ERROR_VARIABLE missing_command GET "${original}" tests ${index} command 0)
  get_filename_component(command_name "${command}" NAME_WE)
  # CTest omits the command for a target executable that has not been built yet.
  if((missing_command OR NOT command_name STREQUAL "cmake") AND NOT name IN_LIST analysis_checks)
    list(APPEND executable_tests "${name}")
  endif()
endforeach()
list(SORT executable_tests)
if(NOT primary_names OR NOT primary_names STREQUAL executable_tests)
  message(FATAL_ERROR "Primary inventory must contain exactly the headless executable tests. Expected: ${executable_tests}. Actual: ${primary_names}")
endif()

set(combined_names ${primary_names} ${remaining_names})
list(SORT combined_names)
if(NOT combined_names STREQUAL original_names)
  message(FATAL_ERROR "Primary and remaining tests must cover the original inventory exactly once")
endif()

# The separate CI invocations must retain the complete preset, including
# implicit fixture setup and any new checks without a group label.
read_inventory("${BUILD_DIR}" analysis -L "^static-analysis$")
read_inventory("${BUILD_DIR}" packages -L "^package-consumer$")
read_inventory("${BUILD_DIR}" other -LE "^(primary_core|static-analysis|package-consumer)$")
read_names("${analysis}" analysis_names)
read_names("${packages}" package_names)
read_names("${other}" other_names)
foreach(check IN LISTS analysis_checks)
  if(NOT check IN_LIST analysis_names)
    message(FATAL_ERROR "Static analysis must include ${check}")
  endif()
endforeach()
if("package_install" IN_LIST original_names AND NOT package_names STREQUAL
    "about_package_no_json;consumer_example;package_contract;package_cross_compiler;package_install")
  message(FATAL_ERROR "Incomplete package and consumer checks: ${package_names}")
endif()
set(partition ${primary_names} ${analysis_names} ${package_names} ${other_names})
list(SORT partition)
if(NOT partition STREQUAL original_names)
  message(FATAL_ERROR "Grouped CI runs must cover the preset exactly once")
endif()

# GCC and Windows report the executable tests and project checks together.
read_inventory("${BUILD_DIR}" mixed -LE "^(static-analysis|package-consumer)$")
read_names("${mixed}" mixed_names)
set(expected_mixed ${primary_names} ${other_names})
list(SORT expected_mixed)
if(NOT mixed_names STREQUAL expected_mixed OR NOT "ctest_report" IN_LIST mixed_names)
  message(FATAL_ERROR "Mixed core run must include executable tests and core project checks")
endif()

set(fixture_dir "${BUILD_DIR}/primary-core-inventory")
file(WRITE "${fixture_dir}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(PrimaryCoreInventory NONE)
enable_testing()
include("${REGISTRATION_SCRIPT}")
add_test(NAME remaining_check COMMAND "${CMAKE_COMMAND}" -E true)
if(ADD_CORE_TEST)
  add_primary_core_test(new_core_test "${CMAKE_COMMAND}" -E true)
endif()
]=])
execute_process(
  COMMAND "${CMAKE_COMMAND}" -S "${fixture_dir}" -B "${fixture_dir}/build" -G "${GENERATOR}"
    "-DREGISTRATION_SCRIPT=${CMAKE_CURRENT_LIST_DIR}/register_primary_core.cmake" -DADD_CORE_TEST=ON
  COMMAND_ERROR_IS_FATAL ANY)
read_inventory("${fixture_dir}/build" added_primary -L "^primary_core$")
read_inventory("${fixture_dir}/build" added_remaining -LE "^primary_core$")
read_names("${added_primary}" added_primary_names)
read_names("${added_remaining}" added_remaining_names)
if(NOT added_primary_names STREQUAL "new_core_test" OR NOT added_remaining_names STREQUAL "remaining_check")
  message(FATAL_ERROR "A newly registered headless test must appear only in the primary inventory")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -S "${fixture_dir}" -B "${fixture_dir}/build" -DADD_CORE_TEST=OFF
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(
  COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${fixture_dir}/build" --no-tests=error -L "^primary_core$"
  RESULT_VARIABLE empty_result OUTPUT_VARIABLE empty_output ERROR_VARIABLE empty_error)
if(empty_result EQUAL 0 OR NOT "${empty_output}${empty_error}" MATCHES "No tests were found")
  message(FATAL_ERROR "An empty primary inventory must fail with a no-tests diagnostic: ${empty_output}${empty_error}")
endif()
