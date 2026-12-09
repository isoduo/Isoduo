cmake_minimum_required(VERSION 3.25)
# Readers of the UI environment that work through a narrow interface. UiState is only a name to them: none of
# these files may include core_internal.hpp, which defines it, directly or through another header.
set(restrictedFiles
  src/host_session.hpp
  src/host_session.cpp
  src/pointer_routing.hpp
  src/pointer_routing.cpp
  src/layout.cpp
  src/semantic_tree.cpp
  src/uia_provider.cpp
  src/linux_accessibility.cpp)

# Follows the includes of `path` (relative to SOURCE_DIR); `chain` is how the check got there.
function(check_includes path chain)
  get_property(checked GLOBAL PROPERTY checkedFiles)
  if(path IN_LIST checked)
    return()
  endif()
  set_property(GLOBAL APPEND PROPERTY checkedFiles "${path}")
  file(READ "${SOURCE_DIR}/${path}" content)
  string(REGEX REPLACE "//[^\n]*" "" content "${content}")
  string(REGEX MATCHALL "#[ \t]*include[ \t]*[\"<][^\">\n]+[\">]" directives "${content}")
  cmake_path(GET path PARENT_PATH directory)
  foreach(directive IN LISTS directives)
    string(REGEX REPLACE "^[^\"<]*[\"<](.*)[\">]$" "\\1" name "${directive}")
    cmake_path(GET name FILENAME filename)
    if(filename STREQUAL "core_internal.hpp")
      message(FATAL_ERROR "A restricted reader includes core_internal.hpp:\n  ${chain} -> ${name}")
    endif()
    # Names found in none of these are system, third-party or generated headers.
    foreach(base IN ITEMS "${directory}" src include)
      set(included "${base}/${name}")
      if(EXISTS "${SOURCE_DIR}/${included}")
        cmake_path(NORMAL_PATH included)
        check_includes("${included}" "${chain} -> ${included}")
        break()
      endif()
    endforeach()
  endforeach()
endfunction()

foreach(path IN LISTS restrictedFiles)
  if(NOT EXISTS "${SOURCE_DIR}/${path}")
    message(FATAL_ERROR "Restricted file is missing: ${path}")
  endif()
  check_includes("${path}" "${path}")
endforeach()
