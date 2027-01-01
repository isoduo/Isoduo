include_guard()
include("${CMAKE_CURRENT_LIST_DIR}/VerificationRequest.cmake")

# A stress suite runs only for a manual Release dispatch on main whose
# eligibility job succeeded, on a disposable GitHub-hosted Windows runner.
function(candidate_runner_identity out)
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

# Both suites own the foreground desktop, clipboard and focus, so they share
# one lock. It lasts until the calling process ends.
function(lock_candidate_desktop)
  file(LOCK "$ENV{LOCALAPPDATA}/IsoduoCandidateDesktop.lock" GUARD PROCESS TIMEOUT 0
    RESULT_VARIABLE lock)
  if(NOT lock STREQUAL "0")
    message(FATAL_ERROR "Candidate desktop is already in use")
  endif()
endfunction()
