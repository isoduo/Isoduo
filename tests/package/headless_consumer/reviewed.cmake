# Each invocation gets its own diagnostics directory. Retain comparison failures
# until the next invocation of the same test.
file(REMOVE_RECURSE "${OUTPUT}")
file(MAKE_DIRECTORY "${OUTPUT}")
set(reference "${SCENE}/${ROW}.png")
file(SHA256 "${reference}" before)
if(MODE STREQUAL "same")
  foreach(run first second)
    execute_process(COMMAND "${CONSUMER}" "${ROW}" same "${SCENE}" "${OUTPUT}/${run}"
      COMMAND_ERROR_IS_FATAL ANY)
  endforeach()
else()
  execute_process(COMMAND "${CONSUMER}" "${ROW}" "${MODE}" "${SCENE}" "${OUTPUT}/control"
    COMMAND_ERROR_IS_FATAL ANY)
endif()
file(SHA256 "${reference}" after)
if(NOT before STREQUAL after)
  message(FATAL_ERROR "Reviewed comparison modified ${reference}")
endif()
