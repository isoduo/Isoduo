# Mask only this test process's supported ICU sonames with the same stub.
get_filename_component(directory "${STUB}" DIRECTORY)
get_filename_component(library "${STUB}" NAME)
foreach(major RANGE 60 99)
  file(CREATE_LINK "${library}" "${directory}/${library}.${major}" SYMBOLIC)
endforeach()
