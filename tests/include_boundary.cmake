cmake_minimum_required(VERSION 3.25)
# Readers of the UI environment that work through a narrow interface. UiState is only a name to them: none of
# these files may include core_internal.hpp, which defines it, directly or through another header, and none of the
# headers they reach may define UiState. The component type modules (everything under src/components/) are readers too
# (ADR 0024); the compiler checks the same wall on each module, with component_wall.hpp.
set(restrictedFiles
  src/component_store.hpp
  src/operation_coordinator.hpp
  src/application_callback.hpp
  src/component_context.hpp
  src/host_session.hpp
  src/host_session.cpp
  src/frame_preparation.cpp
  src/pointer_routing.hpp
  src/pointer_routing.cpp
  src/layout.cpp
  src/semantic_tree.cpp
  src/uia_provider.cpp
  src/linux_accessibility.cpp)
file(GLOB moduleFiles RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/src/components/*")
list(APPEND restrictedFiles ${moduleFiles})
list(LENGTH moduleFiles moduleCount)
if(moduleCount LESS 13)
  message(FATAL_ERROR "Found only ${moduleCount} files under src/components/; the component modules are missing")
endif()

# Follows the includes of `path` (relative to SOURCE_DIR); `chain` is how the check got there.
function(check_includes path chain confirmation)
  if(confirmation AND path MATCHES "^src/(components/|field_connection\\.hpp$|rich_text\\.hpp$)")
    message(FATAL_ERROR "Confirmation groups reach concrete field code:\n  ${chain}")
  endif()
  get_property(checked GLOBAL PROPERTY "checkedFiles${confirmation}")
  if(path IN_LIST checked)
    return()
  endif()
  set_property(GLOBAL APPEND PROPERTY "checkedFiles${confirmation}" "${path}")
  file(READ "${SOURCE_DIR}/${path}" content)
  string(REGEX REPLACE "//[^\n]*" "" content "${content}")
  if(content MATCHES "(class|struct)[ \t\n]+UiState[ \t\n]*(final[ \t\n]*)?[:{]")
    message(FATAL_ERROR "A restricted reader reaches a definition of UiState:\n  ${chain}")
  endif()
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
        check_includes("${included}" "${chain} -> ${included}" "${confirmation}")
        break()
      endif()
    endforeach()
  endforeach()
endfunction()

foreach(path IN LISTS restrictedFiles)
  if(NOT EXISTS "${SOURCE_DIR}/${path}")
    message(FATAL_ERROR "Restricted file is missing: ${path}")
  endif()
  check_includes("${path}" "${path}" FALSE)
endforeach()

foreach(path IN ITEMS src/confirmation_groups.hpp src/confirmation_groups.cpp)
  check_includes("${path}" "${path}" TRUE)
endforeach()

# The native adapters can translate deadlines and compositor callbacks into frame
# opportunities. Sampling UI time and dispatching application callbacks belong to
# HostSession, including when an adapter already has access to UiState.
# The compiler enforces that (frame_ownership.cmake); these names catch the public clock source too.
function(native_preparation_use source out)
  string(REGEX REPLACE "//[^\n]*" "" code "${source}")
  string(REGEX MATCH
    "(^|[^A-Za-z0-9_])(HostFrame|withFrameTime|dispatchFrames|advanceFrameTime|framesReady|animationTime|beginAnimationFrame|transitionFramePending|FramePreparation)([^A-Za-z0-9_]|$)"
    violation "${code}")
  set("${out}" "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

native_preparation_use("UiState::HostFrame pendingSample(state, now);" forbiddenSample)
native_preparation_use("state.dispatchFrames();" forbiddenDispatch)
native_preparation_use("retryAt = now; if (window->prepareFrame()) window->requestFrame();" nativePacing)
if(NOT forbiddenSample STREQUAL "HostFrame" OR NOT forbiddenDispatch STREQUAL "dispatchFrames" OR nativePacing)
  message(FATAL_ERROR "Native frame preparation boundary rejected a pacing control or accepted an ownership violation")
endif()

foreach(path IN ITEMS src/desktop_host.cpp src/desktop_host.hpp src/desktop_linux.cpp
                      src/linux_window.hpp src/linux_wayland.cpp src/linux_x11.cpp)
  file(READ "${SOURCE_DIR}/${path}" source)
  native_preparation_use("${source}" violation)
  if(violation)
    message(FATAL_ERROR "Native adapter takes over frame preparation: ${path} uses ${violation}")
  endif()
endforeach()

# A module hands the foundation its whole handle (*this); it never reads the handle's Ui pointer itself (ADR 0024). The
# compiler cannot refuse that, since a handle's members are the handle's own, so the name is refused here.
foreach(path IN LISTS moduleFiles)
  file(STRINGS "${SOURCE_DIR}/${path}" uses REGEX "(^|[^A-Za-z0-9_])ui_([^A-Za-z0-9_]|$)")
  if(uses)
    list(LENGTH uses useCount)
    message(FATAL_ERROR "A component module names a handle's ui_ (${useCount} lines): ${path}")
  endif()
endforeach()

# Each module file ends with the compiler's half of the wall, so that a module added later cannot skip it.
foreach(path IN LISTS moduleFiles)
  if(path MATCHES "\\.cpp$")
    file(READ "${SOURCE_DIR}/${path}" content)
    if(NOT content MATCHES "#include \"component_wall\\.hpp\"")
      message(FATAL_ERROR "A component module does not include component_wall.hpp: ${path}")
    endif()
  endif()
endforeach()
