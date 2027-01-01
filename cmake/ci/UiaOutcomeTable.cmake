include_guard()

# A table for people, derived from the UIA run. It is the only evidence file
# which leaves the runner, so every name and outcome comes from the caller's
# constants and nothing is copied from a log. The draft gate does not read it.
# An empty path means no table.

function(uia_table_write path table)
  file(WRITE "${path}.tmp" "${table}")
  file(RENAME "${path}.tmp" "${path}")
endfunction()

function(uia_table_create path)
  set(repository "$ENV{GITHUB_REPOSITORY}")
  set(revision "$ENV{GITHUB_SHA}")
  set(run "$ENV{GITHUB_RUN_ID}")
  set(attempt "$ENV{GITHUB_RUN_ATTEMPT}")
  if(NOT repository MATCHES "^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$" OR NOT revision MATCHES "^[0-9a-f]+$"
     OR NOT run MATCHES "^[0-9]+$" OR NOT attempt MATCHES "^[0-9]+$")
    message(FATAL_ERROR "Incomplete outcome table identity")
  endif()
  set(table "repository\t${repository}\nrevision\t${revision}\nrun\t${run}\nattempt\t${attempt}\n")
  string(APPEND table "configuration\twindows-clang-cl-release\nappearance\titeration\tcase\toutcome\n")
  foreach(appearance IN ITEMS web material)
    string(APPEND table "${appearance}\t0\tpreflight\tnot-started\n")
  endforeach()
  foreach(appearance IN ITEMS web material)
    foreach(iteration RANGE 1 20)
      string(APPEND table "${appearance}\t${iteration}\titeration\tnot-started\n")
    endforeach()
  endforeach()
  uia_table_write("${path}" "${table}")
endfunction()

# Set the preflight or iteration row's state. Extra arguments are
# "case<TAB>outcome" rows to list under it.
function(uia_table_set path appearance iteration row state)
  if(path STREQUAL "")
    return()
  endif()
  set(rows "${appearance}\t${iteration}\t${row}\t${state}\n")
  foreach(outcome IN LISTS ARGN)
    string(APPEND rows "${appearance}\t${iteration}\t${outcome}\n")
  endforeach()
  file(READ "${path}" table)
  string(REGEX REPLACE "\n${appearance}\t${iteration}\t${row}\t[a-z-]+\n" "\n${rows}" table "${table}")
  uia_table_write("${path}" "${table}")
endfunction()
