# Use this for headless executable tests in the core build.
function(add_primary_core_test name)
  add_test(NAME "${name}" COMMAND ${ARGN})
  set_property(TEST "${name}" APPEND PROPERTY LABELS primary_core)
endfunction()
