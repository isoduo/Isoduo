cmake_minimum_required(VERSION 3.25)

file(WRITE "${SHARD}.result" "failed")
file(STRINGS "${SHARD}.txt" sources ENCODING UTF-8)
if(NOT sources)
  message(FATAL_ERROR "Empty ${CHECK} shard ${SHARD}")
endif()

# Clang uses backslashes in Windows diagnostic paths. Match either separator.
string(REGEX REPLACE "([][+.*()?^$|])" "\\\\\\1" sourceFilter "${SOURCE_DIR}")
string(REPLACE "/" "[/\\\\]" sourceFilter "${sourceFilter}")
set(projectHeaders "^${sourceFilter}[/\\\\](${PATHS})[/\\\\]")

execute_process(
  COMMAND "${CLANG_TIDY}" "--config-file=${SOURCE_DIR}/.clang-tidy" "--checks=-*,${CHECK}"
    "-p=${BUILD_DIR}" "--header-filter=${projectHeaders}" ${sources}
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE output ERROR_VARIABLE errors ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE
  RESULT_VARIABLE tidy)
set(diagnostics "${output}\n${errors}\n")
if(NOT tidy STREQUAL "0")
  message(SEND_ERROR "${CHECK} failed: ${tidy}")
endif()

if(CHECK STREQUAL "readability-identifier-naming")
  include("${CMAKE_CURRENT_LIST_DIR}/private_static_naming.cmake")
  # clang-query retains every AST in a single invocation. Bound its memory use.
  list(LENGTH sources count)
  math(EXPR last "${count} - 1")
  foreach(offset RANGE 0 ${last} 8)
    list(SUBLIST sources ${offset} 8 batch)
    find_private_static_naming_violations(violations "${projectHeaders}" "-p=${BUILD_DIR}" ${batch})
    if(violations)
      string(APPEND diagnostics "${violations}\n")
      message(SEND_ERROR "${violations}")
      set(rejected TRUE)
    endif()
  endforeach()
endif()
file(WRITE "${SHARD}.log" "${diagnostics}")
if(tidy STREQUAL "0" AND NOT rejected)
  file(WRITE "${SHARD}.result" "passed")
endif()
