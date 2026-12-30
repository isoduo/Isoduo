# A CTest JUnit case counts only when it appears exactly once and ran to a pass.
# Failed cases report status="fail", and skipped or disabled cases never report "run".
# `cases` is the list of <testcase ...> start tags. `found` receives the matches
# for `name`, for the caller's message.
function(junit_case_completed cases name found completed)
  list(FILTER cases INCLUDE REGEX " name=\"${name}\"")
  list(LENGTH cases count)
  set(result TRUE)
  if(NOT count EQUAL 1 OR NOT cases MATCHES " status=\"run\"")
    set(result FALSE)
  endif()
  set(${found} "${cases}" PARENT_SCOPE)
  set(${completed} ${result} PARENT_SCOPE)
endfunction()
