# The verdict stores outcomes separately from plan rows. The comparison
# includes each outcome in its exception row.
function(expect_package_exception key row outcome)
  foreach(field IN ITEMS actual proposed)
    string(JSON type TYPE "${row}" "${field}")
    string(JSON value GET "${row}" "${field}")
    if(NOT type STREQUAL "BOOLEAN" OR value)
      message(FATAL_ERROR "Expected ${field} to be false for ${key}, got ${type} ${value}")
    endif()
  endforeach()
  string(JSON status GET "${row}" status)
  string(JSON reason GET "${row}" reason)
  if(NOT status STREQUAL "exception" OR NOT reason STREQUAL "requires-windows-clang-cl" OR
     NOT outcome STREQUAL "not-applicable")
    message(FATAL_ERROR "Wrong exception for ${key}: ${status}, ${reason}, ${outcome}")
  endif()
endfunction()
