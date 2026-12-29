include("${CMAKE_CURRENT_LIST_DIR}/CandidateIterations.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/VerificationRequest.cmake")

function(clipboard_trial_request out)
  verification_request()
  set(identity "")
  if(actual STREQUAL "candidate" AND "$ENV{RELEASE_DECISION}" STREQUAL "success"
     AND "$ENV{GITHUB_ACTIONS}" STREQUAL "true" AND "$ENV{RUNNER_OS}" STREQUAL "Windows"
     AND "$ENV{RUNNER_ENVIRONMENT}" STREQUAL "github-hosted")
    string(JSON revision GET "${request}" revision)
    string(JSON attempt GET "${request}" request_id)
    set(identity "candidate/${revision}/${attempt}/windows-clang-cl-release")
  endif()
  set("${out}" "${identity}" PARENT_SCOPE)
endfunction()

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
