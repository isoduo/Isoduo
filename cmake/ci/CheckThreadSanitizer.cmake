execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "TSAN_OPTIONS=halt_on_error=1:exitcode=66" "${PROGRAM}" "${MODE}"
  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 15)
if(error MATCHES "unexpected memory mapping|incompatible memory layout|personality\\(|unable to mmap")
  message(FATAL_ERROR "ThreadSanitizer runner incompatibility (${MODE}):\n${error}")
endif()
if(MODE STREQUAL "race" AND result STREQUAL "66" AND
   error MATCHES "WARNING: ThreadSanitizer: data race")
  message(STATUS "Expected ThreadSanitizer control report:\n${error}")
  return()
endif()
if(MODE STREQUAL "synchronized" AND result STREQUAL "0" AND error STREQUAL "")
  return()
endif()
message(FATAL_ERROR "ThreadSanitizer control ${MODE} exited with ${result}:\n${output}${error}")
