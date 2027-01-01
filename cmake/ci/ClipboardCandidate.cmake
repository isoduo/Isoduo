include("${CMAKE_CURRENT_LIST_DIR}/CandidateIterations.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/CandidateDesktop.cmake")

function(clipboard_trial_result out identity exit_code rows)
  if(NOT exit_code STREQUAL "0")
    set(problem "Host exited with ${exit_code}")
  else()
    candidate_iterations(problem "${identity}" 100 "${rows}"
      "AC08-pointer-clipboard\tPASS\tclick caret=5, shift-click=5..8, drag=0..5, Ctrl+C=ok, fixture write=ok, Ctrl+V=ok, Ctrl+Z=ok; user clipboard text restored=yes"
      "AC08-clipboard-contention\tPASS\t60ms clipboard hold: copy=ok, paste=ok, fixture write=ok, clipboard text restore=ok")
  endif()
  set("${out}" "${problem}" PARENT_SCOPE)
endfunction()
