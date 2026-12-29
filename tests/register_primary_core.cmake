# Use this for headless executable tests in the core build.
function(add_primary_core_test name)
  add_test(NAME "${name}" COMMAND ${ARGN})
  set_property(TEST "${name}" APPEND PROPERTY LABELS primary_core)
  if(ISODUO_LINUX_SANITIZERS)
    set_property(TEST "${name}" APPEND PROPERTY LABELS linux_sanitizers)
    set_property(TEST "${name}" APPEND PROPERTY ENVIRONMENT ${isoduo_sanitizer_environment})
  endif()
endfunction()
