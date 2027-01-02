cmake_minimum_required(VERSION 3.25)
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/primary-core-inventory-fixture-${suffix}")

function(write_test out name program labels)
  list(JOIN ARGN " " properties)
  set(${out} "${${out}}add_test([=[${name}]=] \"${program}\")\nset_tests_properties([=[${name}]=] PROPERTIES LABELS \"${labels}\" ${properties})\n"
    PARENT_SCOPE)
endfunction()

# CTest lists these programs without running them.
set(program "${root}/suite.exe")
set(required)
foreach(name IN ITEMS components.labelsAssociateByTargetId Button.buttonActivatesOncePerPress)
  write_test(required "${name}" "${program}" primary_core)
endforeach()
write_test(required ctest_report "${CMAKE_COMMAND}" project)
set(analysis)
foreach(name IN ITEMS identifier_naming empty_catch exception_escape cpp_diagnostics)
  write_test(analysis "${name}" "${CMAKE_COMMAND}" static-analysis PROCESSORS 4)
endforeach()

function(check_inventory case diagnostic tests)
  file(WRITE "${root}/${case}/CTestTestfile.cmake" "${tests}")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${root}/${case}" "-DGENERATOR=${GENERATOR}"
    -P "${CMAKE_CURRENT_LIST_DIR}/primary_core_inventory.cmake"
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE error)
  string(REGEX REPLACE "[ \r\n]+" " " error "${error}")
  if(diagnostic STREQUAL "")
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "${case}: complete inventory failed: ${error}")
    endif()
  elseif(result EQUAL 0 OR NOT error MATCHES "${diagnostic}")
    message(FATAL_ERROR "${case}: expected '${diagnostic}', got exit ${result}: ${error}")
  endif()
endfunction()

write_test(unlabeled Button.unlabeled "${program}" other)
check_inventory(unlabeled "Primary inventory must contain exactly the headless executable tests" "${required}${analysis}${unlabeled}")
write_test(script script_check "${CMAKE_COMMAND}" primary_core)
check_inventory(script "Primary inventory must contain exactly the headless executable tests" "${required}${analysis}${script}")
check_inventory(analysis "Static analysis must include identifier_naming" "${required}")
string(REPLACE "PROCESSORS 4" "" overlapping "${analysis}")
check_inventory(overlapping "identifier_naming must reserve 4 processors" "${required}${overlapping}")
# Without the analysis tools, a program which only skips stands in for each check.
set(skipped)
foreach(name IN ITEMS identifier_naming empty_catch exception_escape cpp_diagnostics)
  write_test(skipped "${name}" "${root}/isoduo_skip_identifier_naming" static-analysis)
endforeach()
check_inventory(skipped "" "${required}${skipped}")
write_test(archive button_archive "${CMAKE_COMMAND}" project PROCESSORS 2)
check_inventory(archive "button_archive must reserve 4 processors" "${required}${analysis}${archive}")
write_test(benchmark component_benchmark_report "${CMAKE_COMMAND}" project)
check_inventory(benchmark "component_benchmark_report must run alone" "${required}${analysis}${benchmark}")
write_test(twice Button.twice "${program}" primary_core)
check_inventory(duplicate "Duplicate CTest name: Button.twice" "${required}${analysis}${twice}${twice}")
# Names which the line scan cannot split safely still reach the same checks.
write_test(odd "odd [name] \\ here" "${program}" other)
check_inventory(odd "Primary inventory must contain exactly the headless executable tests" "${required}${analysis}${odd}")

# As many cases as a full core build. The test's time limit covers a scan
# whose cost grows with the square of the inventory.
set(cases)
foreach(index RANGE 1 1700)
  write_test(cases "Suite.case${index}" "${program}" primary_core)
endforeach()
check_inventory(full "" "${required}${analysis}${cases}")
file(REMOVE_RECURSE "${root}")
