# The build stamp check for source-revision.txt. cmake/SourceRevision.cmake is
# its only writer: dirty is "false", "true" or "unknown", and only "false"
# identifies a clean build.

# `stamp` is the whole file, or empty when the file is absent.
function(is_clean_build_stamp stamp revision out)
  if(stamp STREQUAL "commit=${revision}\ndirty=false\n")
    set(${out} TRUE PARENT_SCOPE)
  else()
    set(${out} FALSE PARENT_SCOPE)
  endif()
endfunction()

# For callers which record the revision of a clean build. Otherwise empty.
function(clean_build_stamp_revision stamp out)
  set(revision "")
  if(stamp MATCHES "^commit=([0-9a-f]+)\ndirty=false\n$")
    set(revision "${CMAKE_MATCH_1}")
  endif()
  set(${out} "${revision}" PARENT_SCOPE)
endfunction()
