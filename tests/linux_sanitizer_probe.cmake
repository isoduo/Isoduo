execute_process(COMMAND "${PROBE}" "${DETECTOR}"
  RESULT_VARIABLE result ERROR_VARIABLE diagnostic)
message("${diagnostic}")
if(NOT result STREQUAL "1" OR NOT diagnostic MATCHES "${EXPECTED}"
    OR NOT diagnostic MATCHES "linux_sanitizer_probe[.]cpp:[0-9]+")
  message(FATAL_ERROR "Expected a fatal, symbolized ${DETECTOR} diagnostic, got exit ${result}")
endif()
