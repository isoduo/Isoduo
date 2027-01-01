cmake_minimum_required(VERSION 3.25)
set(fixture "${CMAKE_CURRENT_BINARY_DIR}/headless-inventory-fixture")
file(MAKE_DIRECTORY "${fixture}/source/tests")
file(WRITE "${fixture}/source/tests/cases.cpp" "TEST(example, first) {}\n")
file(WRITE "${fixture}/expected.tsv"
  "example.first\tAll\tFirst\nexample.second\tAll\tSecond\nother.first\tAll\tFirst\nother.second\tAll\tSecond\n")

# Stands in for a test program: it answers --gtest_list_tests with the cases of one suite.
function(write_program out name suite)
  if(CMAKE_HOST_WIN32)
    set(program "${fixture}/${name}.cmd")
    set(text "@echo off\necho ${suite}.\n")
    foreach(case IN LISTS ARGN)
      string(APPEND text "echo   ${case}\n")
    endforeach()
    file(WRITE "${program}" "${text}")
  else()
    set(program "${fixture}/${name}.sh")
    set(text "#!/bin/sh\necho '${suite}.'\n")
    foreach(case IN LISTS ARGN)
      string(APPEND text "echo '  ${case}'\n")
    endforeach()
    file(WRITE "${program}" "${text}")
    file(CHMOD "${program}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
  endif()
  set(${out} "${program}" PARENT_SCOPE)
endfunction()
write_program(example_program example example first second)
write_program(extended_program extended example first second third)
write_program(other_program other other first second)

# Every further argument registers one case as program:case.
function(check_inventory diagnostic)
  file(WRITE "${fixture}/CTestTestfile.cmake" "")
  foreach(registration IN LISTS ARGN)
    string(REGEX MATCH "^([^:]+):(.+)$" matched "${registration}")
    set(program "${${CMAKE_MATCH_1}_program}")
    set(name "${CMAKE_MATCH_2}")
    file(APPEND "${fixture}/CTestTestfile.cmake"
      "add_test(${name} \"${program}\" \"--gtest_filter=${name}\")\n")
  endforeach()
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${fixture}" "-DINVENTORY=${fixture}/expected.tsv"
    "-DSOURCE_DIR=${fixture}/source" -P "${CMAKE_CURRENT_LIST_DIR}/headless_case_inventory.cmake"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  string(REGEX REPLACE "[ \r\n]+" " " error "${error}")
  if(diagnostic STREQUAL "")
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "Complete inventory failed: ${error}")
    endif()
  elseif(result EQUAL 0 OR NOT error MATCHES "${diagnostic}")
    message(FATAL_ERROR "Expected '${diagnostic}', got exit ${result}: ${error}")
  endif()
endfunction()

set(complete example:example.first example:example.second other:other.first other:other.second)
check_inventory("" ${complete})
check_inventory("Missing: example.second\\." example:example.first other:other.first other:other.second)
check_inventory("Duplicate discovered case: example.first\\." ${complete} example:example.first)
check_inventory("Unexpected: example.third\\."
  extended:example.first extended:example.second extended:example.third other:other.first other:other.second)
# A compiled case that neither CTest nor the inventory knows.
check_inventory("Missing: \\. Unexpected: \\. .*Not run by any test: example.third\\."
  extended:example.first extended:example.second other:other.first other:other.second)
check_inventory("A test program was not built" ${complete} example:example_NOT_BUILT)
# One program carries the other's list: its own cases go missing and the other's appear twice.
check_inventory("Missing: example.first;example.second\\..*Duplicate discovered case: other.first;other.second\\..*Not held by its program: other.first;other.second\\."
  example:other.first example:other.second other:other.first other:other.second)
# Each of two programs carries the other's list, so every name is present once.
check_inventory("Missing: \\. Unexpected: \\. Duplicate discovered case: \\. Not held by its program: example.first"
  other:example.first other:example.second example:other.first example:other.second)
# A suite that only the sources know, as in a program CTest registers as one test.
file(APPEND "${fixture}/source/tests/cases.cpp" "TEST(undiscovered, first) {}\n")
check_inventory("Suites that no inventory covers: undiscovered" ${complete})
