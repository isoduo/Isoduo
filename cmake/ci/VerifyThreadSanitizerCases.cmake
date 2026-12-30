cmake_minimum_required(VERSION 3.25)

# CTest can succeed with skipped tests or a partially populated label.
set(expected tsan_synchronized tsan_race core_regressions
  tsan_diagnostic_queue tsan_post_to_ui_thread tsan_post_rejection_from_worker
  host_claim.HostClaim.exclusiveHost
  host_claim.HostClaim.rendererFailureEndsWithHost
  host_claim.HostClaim.inputAndWindowStateEndWithHost
  host_claim.HostClaim.partialAttachmentRollsBack
  host_claim.HostClaim.diagnosticSurvivesHostRelease
  host_claim.HostClaim.simultaneousClaims)
file(READ "${REPORT}" junit)
string(REGEX MATCHALL "<testcase [^>]+>" cases "${junit}")
foreach(row IN LISTS cases)
  if(NOT row MATCHES " status=\"run\"" OR NOT row MATCHES " name=\"([^\"]+)\"")
    message(FATAL_ERROR "Unsuccessful ThreadSanitizer case: ${row}")
  endif()
  list(APPEND actual "${CMAKE_MATCH_1}")
endforeach()
list(SORT expected)
list(SORT actual)
if(NOT actual STREQUAL expected)
  message(FATAL_ERROR "ThreadSanitizer expected ${expected}, got ${actual}")
endif()
