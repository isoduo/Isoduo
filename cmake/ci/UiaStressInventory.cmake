include_guard()

# Full uia_client contract. UIA16 was retired and the physical DPI trial
# is separate from the logical font-size assertion in the full client.
set(uia_stress_cases
  "UIA01 tree and identity" "UIA02 Invoke" "UIA03 Toggle"
  "UIA04 radio selection" "UIA05 dropdown" "UIA06 slider" "UIA07 Value"
  "UIA08 DocumentRange" "UIA09 list" "UIA09 option HelpText empty"
  "UIA09 disabled row not focusable" "UIA09 offscreen sibling navigation"
  "UIA10 cached edit" "UIA10 structure event" "UIA11 progress"
  "UIA12 rapid window transitions" "UIA12 window opened event"
  "UIA12 dialog navigation" "UIA12 window closed event" "UIA12 modal window"
  "UIA12 background" "UIA13 tooltip" "UIA13 tooltip closed event"
  "UIA14 field focus" "UIA14 list focus" "UIA14 focus event"
  "UIA15 status mapping" "UIA18 renderer lifecycle" "UIA19 removal" "UIA19 close")

# Judge one iteration's log. Rows are "name<TAB>outcome" made only from the
# names above and fixed outcomes. Problem is empty when every row passed.
function(uia_stress_log_outcomes path appearance rows_out problem_out)
  set(rows "")
  set(problem "")
  macro(uia_row name outcome message)
    list(APPEND rows "${name}\t${outcome}")
    if(NOT "${outcome}" STREQUAL "passed" AND problem STREQUAL "")
      set(problem "${path}: ${message}")
    endif()
  endmacro()

  file(STRINGS "${path}" lines REGEX "^[0-9]+: (UIA|Host exit)")
  list(TRANSFORM lines REPLACE "^[0-9]+: " "")
  foreach(case IN LISTS uia_stress_cases)
    set(matches "${lines}")
    list(FILTER matches INCLUDE REGEX "^${case}: ")
    list(LENGTH matches count)
    if(count EQUAL 0)
      set(outcome missing)
    elseif(count GREATER 1)
      set(outcome duplicate)
    elseif(matches MATCHES "^${case}: PASS( |$)")
      set(outcome passed)
    elseif(matches MATCHES "^${case}: FAIL( |$)")
      set(outcome failed)
    else()
      set(outcome unrecognized)
    endif()
    uia_row("${case}" ${outcome} "expected one passing ${case}")
  endforeach()
  set(names "UIA08 selection and UIA17 size" "UIA18 handled and unhandled"
    "Host exit full" "Host exit handled" "Host exit unhandled")
  set(wanted "UIA08 selection=1 geometry=1 UIA17 size=1"
    "UIA18 renderer lifecycle: PASS handled=1 unhandled=1"
    "Host exit full: 0" "Host exit handled: 0" "Host exit unhandled: 12")
  foreach(name expected IN ZIP_LISTS names wanted)
    set(matches "${lines}")
    string(REGEX REPLACE "(: | selection=).*" "" prefix "${expected}")
    list(FILTER matches INCLUDE REGEX "^${prefix}(: | selection=)")
    list(LENGTH matches count)
    if(matches STREQUAL expected)
      set(outcome passed)
    elseif(count EQUAL 0)
      set(outcome missing)
    elseif(count GREATER 1)
      set(outcome duplicate)
    else()
      set(outcome failed)
    endif()
    uia_row("${name}" ${outcome} "expected exactly '${expected}'")
  endforeach()

  file(STRINGS "${path}" summaries REGEX "^1/1 Test +#[0-9]+: uia_${appearance} ")
  set(passing "${summaries}")
  list(FILTER passing INCLUDE REGEX " +[.]+ +Passed +")
  list(LENGTH summaries count)
  list(LENGTH passing passed)
  if(count EQUAL 1 AND passed EQUAL 1)
    set(outcome passed)
  elseif(count EQUAL 0)
    set(outcome missing)
  else()
    set(outcome failed)
  endif()
  if(NOT outcome STREQUAL "passed")
    set(problem "${path}: expected one passing CTest result for uia_${appearance}")
  endif()
  list(APPEND rows "CTest result\t${outcome}")
  set("${rows_out}" "${rows}" PARENT_SCOPE)
  set("${problem_out}" "${problem}" PARENT_SCOPE)
endfunction()

function(validate_uia_stress_log path appearance)
  uia_stress_log_outcomes("${path}" "${appearance}" rows problem)
  if(problem)
    message(FATAL_ERROR "${problem}")
  endif()
endfunction()

function(validate_uia_stress root revision request)
  file(GLOB entries RELATIVE "${root}" "${root}/*")
  foreach(appearance IN ITEMS web material)
    foreach(iteration RANGE 1 20)
      set(id "${appearance}-${iteration}")
      if(NOT id IN_LIST entries OR NOT EXISTS "${root}/${id}/result.txt")
        message(FATAL_ERROR "Missing first-attempt UIA result for ${id}")
      endif()
      list(REMOVE_ITEM entries "${id}")
      file(STRINGS "${root}/${id}/result.txt" row)
      set(expected "${revision};${request};windows-clang-cl-release;${appearance};${iteration};passed")
      if(NOT row STREQUAL expected)
        message(FATAL_ERROR "Mismatched or unsuccessful UIA result for ${id}: ${row}")
      endif()
      validate_uia_stress_log("${root}/${id}/ctest.log" "${appearance}")
    endforeach()
  endforeach()
  if(entries)
    message(FATAL_ERROR "Unexpected UIA iteration evidence: ${entries}")
  endif()
endfunction()
