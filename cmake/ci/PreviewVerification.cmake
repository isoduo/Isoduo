cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../CheckSourceText.cmake")

function(git_read out result)
  execute_process(COMMAND "${GIT_EXECUTABLE}" --no-replace-objects -c core.quotePath=true ${ARGN}
    WORKING_DIRECTORY "${ROOT}" OUTPUT_VARIABLE stdout RESULT_VARIABLE status
    ERROR_QUIET)
  string(REGEX REPLACE "\n$" "" stdout "${stdout}")
  set("${out}" "${stdout}" PARENT_SCOPE)
  set("${result}" "${status}" PARENT_SCOPE)
endfunction()

function(is_commit_id out value)
  string(LENGTH "${value}" length)
  if(length EQUAL 40 AND value MATCHES "^[0-9a-f]+$")
    set("${out}" TRUE PARENT_SCOPE)
  else()
    set("${out}" FALSE PARENT_SCOPE)
  endif()
endfunction()

function(select_preview)
  set(classification full)
  set(documents "")
  set(reason non-pr-event)
  if(NOT EVENT STREQUAL "pull_request")
    return(PROPAGATE classification reason documents)
  endif()

  set(reason comparison-unavailable)
  is_commit_id(valid_base "${BASE}")
  is_commit_id(valid_head "${HEAD}")
  if(NOT git_available OR NOT valid_base OR NOT valid_head)
    return(PROPAGATE classification reason documents)
  endif()
  git_read(shallow result rev-parse --is-shallow-repository)
  if(NOT result STREQUAL "0" OR NOT shallow STREQUAL "false")
    return(PROPAGATE classification reason documents)
  endif()
  git_read(parents result rev-list --parents -1 "${REVISION}")
  if(NOT result STREQUAL "0" OR
     NOT (parents STREQUAL "${REVISION} ${BASE} ${HEAD}" OR REVISION STREQUAL HEAD))
    return(PROPAGATE classification reason documents)
  endif()
  git_read(fork result merge-base --all "${BASE}" "${HEAD}")
  is_commit_id(unique_fork "${fork}")
  if(NOT result STREQUAL "0" OR NOT unique_fork)
    return(PROPAGATE classification reason documents)
  endif()

  # Disabling rename detection represents every move as a deletion and an
  # addition. Raw records let us reject type changes and non-regular files.
  git_read(changes result diff --raw --no-abbrev --no-renames --no-ext-diff
    --no-textconv --ignore-submodules=none "${fork}" "${HEAD}" --)
  if(NOT result STREQUAL "0")
    return(PROPAGATE classification reason documents)
  endif()
  if(changes STREQUAL "")
    set(reason empty-change-set)
    return(PROPAGATE classification reason documents)
  endif()

  # Exact paths reviewed as prose. In particular, third_party/SOURCES.md
  # and the license directory are inputs to the notice and demo checks.
  set(prose_paths
    README.md
    docs/adr/0021-cpp-cmake-and-private-verification.md
    examples/edit_form/README.md
    examples/list_page/README.md
    examples/settings_demo/README.md
    src/BACKEND_MAPPING.md
    tests/uia/README.md)
  set(reason unclassified-change)
  # Refuse records that CMake could interpret as list syntax.
  if(changes MATCHES ";|\\[|\\]|\"")
    return(PROPAGATE classification reason documents)
  endif()
  string(REPLACE "\n" ";" records "${changes}")
  set(changed_documents "")
  foreach(record IN LISTS records)
    if(NOT record MATCHES "^:(000000|100644) (000000|100644) [0-9a-f]+ [0-9a-f]+ ([AMD])\t([A-Za-z0-9_./-]+)$")
      return(PROPAGATE classification reason documents)
    endif()
    set(status "${CMAKE_MATCH_3}")
    set(path "${CMAKE_MATCH_4}")
    if(NOT path IN_LIST prose_paths)
      return(PROPAGATE classification reason documents)
    endif()
    if(NOT status STREQUAL "D")
      list(APPEND changed_documents "${path}")
    endif()
  endforeach()
  set(classification prose)
  set(reason recognized-prose)
  set(documents "${changed_documents}")
  return(PROPAGATE classification reason documents)
endfunction()

foreach(input IN ITEMS ROOT EVENT REVISION PLAN)
  if(NOT DEFINED "${input}" OR "${${input}}" STREQUAL "")
    message(FATAL_ERROR "Preview requires ${input}")
  endif()
endforeach()
file(REMOVE "${PLAN}")
is_commit_id(valid_revision "${REVISION}")
if(NOT valid_revision)
  message(FATAL_ERROR "Invalid preview revision")
endif()
find_package(Git QUIET)
set(git_available FALSE)
if(GIT_FOUND)
  git_read(checked_out result rev-parse HEAD)
  if(result STREQUAL "0")
    if(NOT checked_out STREQUAL REVISION)
      message(FATAL_ERROR "Checked-out revision ${checked_out} differs from requested revision ${REVISION}")
    endif()
    set(git_available TRUE)
  endif()
endif()
select_preview()

set(full_groups "\"core\", \"static-analysis\", \"windows\", \"linux\", \"rendering\", \"package-consumer\"")
set(proposed "${full_groups}")
set(omitted "")
set(explanation "Full verification proposed (${reason}).")
if(classification STREQUAL "prose")
  set(proposed "\"text-integrity\", \"line-endings\"")
  set(omitted "${full_groups}")
  set(explanation "Text integrity and line endings proposed. Core, static analysis, Windows, Linux, rendering and package/consumer checks are proposed for omission because every changed path is recognized prose.")
endif()
file(WRITE "${PLAN}"
  "{\n  \"revision\": \"${REVISION}\",\n  \"classification\": \"${classification}\",\n"
  "  \"reason\": \"${reason}\",\n  \"proposed\": [${proposed}],\n"
  "  \"omitted\": [${omitted}],\n  \"actual\": \"full\"\n}\n")

# Read raw committed bytes, bypassing checkout filters and line-ending
# conversion. Deleted documents still affect classification.
foreach(path IN LISTS documents)
  set(blob "${PLAN}.blob")
  execute_process(COMMAND "${GIT_EXECUTABLE}" --no-replace-objects cat-file blob "${REVISION}:${path}"
    WORKING_DIRECTORY "${ROOT}" OUTPUT_FILE "${blob}" RESULT_VARIABLE result)
  if(NOT result STREQUAL "0")
    file(REMOVE "${blob}")
    message(FATAL_ERROR "Cannot read changed document ${path} at ${REVISION}")
  endif()
  file(READ "${blob}" hex HEX)
  file(REMOVE "${blob}")
  string(REGEX REPLACE "(..)" "x\\1" bytes "${hex}")
  check_source_text("${path}" "${bytes}" FALSE)
  if(bytes MATCHES "x0dx0a")
    message(SEND_ERROR "${path}: CRLF or mixed endings in the committed document")
  endif()
endforeach()

set(summary "### Verification preview\n\nRevision: ${REVISION}\n\n${explanation}\n\nFull verification remains authoritative.\n")
message(STATUS "${summary}")
if(DEFINED ENV{GITHUB_STEP_SUMMARY} AND NOT "$ENV{GITHUB_STEP_SUMMARY}" STREQUAL "")
  file(APPEND "$ENV{GITHUB_STEP_SUMMARY}" "${summary}")
endif()
