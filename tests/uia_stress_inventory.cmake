cmake_minimum_required(VERSION 3.25)
set(revision 0123456789abcdef0123456789abcdef01234567)
set(request 25-1)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/UiaStressInventory.cmake")

if(DEFINED EVIDENCE)
  validate_uia_stress("${EVIDENCE}" "${revision}" "${request}")
  return()
endif()

string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/uia_stress_inventory_${suffix}")
set(output [=[1: UIA01 tree and identity: PASS hr=0x0
1: UIA02 Invoke: PASS
1: UIA03 Toggle: PASS
1: UIA04 radio selection: PASS
1: UIA05 dropdown: PASS
1: UIA06 slider: PASS
1: UIA07 Value: PASS
1: UIA08 selection=1 geometry=1 UIA17 size=1
1: UIA08 DocumentRange: PASS
1: UIA09 option HelpText empty: PASS
1: UIA09 disabled row not focusable: PASS
1: UIA09 offscreen sibling navigation: PASS
1: UIA09 list: PASS
1: UIA10 cached edit: PASS
1: UIA10 structure event: PASS
1: UIA11 progress: PASS
1: UIA12 rapid window transitions: PASS
1: UIA12 window opened event: PASS
1: UIA12 dialog navigation: PASS
1: UIA12 window closed event: PASS
1: UIA12 modal window: PASS
1: UIA12 background: PASS
1: UIA13 tooltip: PASS
1: UIA13 tooltip closed event: PASS
1: UIA14 field focus: PASS
1: UIA14 list focus: PASS
1: UIA14 focus event: PASS
1: UIA15 status mapping: PASS
1: UIA19 removal: PASS hr=0x0
1: Host exit full: 0
1: UIA19 close: PASS hr=0x80040201
1: Host exit handled: 0
1: Host exit unhandled: 12
1: UIA18 renderer lifecycle: PASS handled=1 unhandled=1
]=])
foreach(appearance IN ITEMS web material)
  foreach(iteration RANGE 1 20)
    set(directory "${root}/${appearance}-${iteration}")
    file(WRITE "${directory}/result.txt"
      "${revision}\n${request}\nwindows-clang-cl-release\n${appearance}\n${iteration}\npassed\n")
    file(WRITE "${directory}/ctest.log"
      "${output}1/1 Test #123: uia_${appearance} .............   Passed    2.15 sec\n")
  endforeach()
endforeach()

function(expect diagnostic)
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DEVIDENCE=${root}" -P "${CMAKE_SCRIPT_MODE_FILE}"
    RESULT_VARIABLE result ERROR_VARIABLE errors)
  if(diagnostic STREQUAL "")
    if(NOT result STREQUAL "0")
      message(FATAL_ERROR "Complete UIA inventory rejected: ${errors}")
    endif()
  elseif(result STREQUAL "0" OR NOT errors MATCHES "${diagnostic}")
    message(FATAL_ERROR "Expected '${diagnostic}' from UIA inventory: ${errors}")
  endif()
endfunction()

expect("")
set(last "${root}/material-20")
file(READ "${last}/ctest.log" output)
file(READ "${last}/result.txt" complete)
file(REMOVE "${last}/result.txt")
expect("Missing first-attempt UIA result")
foreach(state IN ITEMS failed cancelled skipped blocked)
  string(REPLACE "passed" "${state}" row "${complete}")
  file(WRITE "${last}/result.txt" "${row}")
  expect("Mismatched or unsuccessful UIA result")
endforeach()
foreach(field IN ITEMS "${revision}" "${request}" "windows-clang-cl-release" material 20)
  string(REPLACE "\n${field}\n" "\nwrong\n" row "\n${complete}")
  string(SUBSTRING "${row}" 1 -1 row)
  file(WRITE "${last}/result.txt" "${row}")
  expect("Mismatched or unsuccessful UIA result")
endforeach()
file(WRITE "${last}/result.txt" "${complete}")
file(COPY "${last}" DESTINATION "${root}/duplicate")
expect("Unexpected UIA iteration evidence")
file(REMOVE_RECURSE "${root}/duplicate")

string(REPLACE "   Passed    2.15 sec" "***Skipped   2.15 sec" skipped "${output}")
file(WRITE "${last}/ctest.log" "${skipped}")
expect("expected one passing CTest result for uia_material")
string(REPLACE "PASS handled=1 unhandled=1" "FAIL handled=1 unhandled=0" failed "${output}")
file(WRITE "${last}/ctest.log" "${failed}")
expect("expected one passing UIA18")
string(REGEX REPLACE "1: UIA18[^\n]*\n" "" incomplete "${output}")
file(WRITE "${last}/ctest.log" "${incomplete}")
expect("expected one passing UIA18")
file(WRITE "${last}/ctest.log" "${output}1: UIA02 Invoke: PASS\n")
expect("expected one passing UIA02")
string(REPLACE "Host exit handled: 0" "Host exit handled: 1" crashed "${output}")
file(WRITE "${last}/ctest.log" "${crashed}")
expect("expected exactly 'Host exit handled: 0'")
file(REMOVE_RECURSE "${root}")
