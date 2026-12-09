# Where product code may catch exceptions (ADR 0022). The framework calls application code through
# detail::UiState::callApplication, so the one handler for those calls is in src/core_internal.hpp.
# Every other handler belongs to a public function, to an entry point the OS or another program calls, cleans up and
# rethrows, or catches one specific environmental or usage-error type. Each entry is `file=number of handlers`; a
# file that is not listed has none. Call application code through callApplication instead of raising a number.
set(allowedCatches
  # Public functions.
  include/isoduo/appearance.hpp=1
  include/isoduo/fonts.hpp=1
  include/isoduo/layout.hpp=1
  include/isoduo/semantics.hpp=1
  src/context_menu.cpp=2
  src/diagnostics.cpp=6        # includes std::ios_base::failure
  src/fonts.cpp=1
  src/layout.cpp=1
  src/linux_fonts.cpp=1
  src/palette.cpp=1
  src/rich_text.cpp=4          # includes std::range_error on clipboard text
  # callApplication, and publicOperation (public_operation.hpp).
  src/core_internal.hpp=1
  src/public_operation.hpp=1
  # Public functions (updateComposition, pasteAsSingleLine, pasteAsMultiLine, Ui::create), UiState::stop reading the
  # message of the exception it records (3), ~HostClaim, and std::invalid_argument turned into invalidValue (3).
  src/core.cpp=11
  # Desktop hosts: public functions, window procedure and event dispatch entry points, startup, teardown and frame
  # failures, cleanup and rethrow.
  src/desktop_host.cpp=15
  src/desktop_linux.cpp=11
  src/renderer_recovery.cpp=1  # StartupError
  # OS and other external entry points.
  src/linux_accessibility.cpp=8
  src/uia_provider.cpp=24
  # Cleanup and rethrow, and the OpenGL debug callback.
  src/linux_wayland.cpp=1
  src/linux_x11.cpp=1
  src/renderer_opengl.cpp=3
  # std::range_error from converting another program's text.
  src/linux_wayland_clipboard.cpp=1
  src/linux_x11_clipboard.cpp=1
  src/linux_x11_ime.cpp=1)

# Fails unless every source under root/src and root/include has exactly the handlers listed in the remaining
# arguments. It reads the sources themselves, so it also covers files the current platform does not build.
function(check_catch_sites root)
  set(expected_files)
  foreach(entry IN LISTS ARGN)
    string(REGEX MATCH "^([^=]+)=([0-9]+)$" matched "${entry}")
    if(NOT matched)
      message(FATAL_ERROR "Malformed catch allowance: ${entry}")
    endif()
    list(APPEND expected_files "${CMAKE_MATCH_1}")
    set(allowed_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
  endforeach()
  file(GLOB_RECURSE files RELATIVE "${root}" "${root}/src/*" "${root}/include/*")
  list(APPEND files ${expected_files})
  list(REMOVE_DUPLICATES files)
  set(failures)
  foreach(path IN LISTS files)
    set(count 0)
    if(path MATCHES "[.](cpp|cc|cxx|c|hpp|h|inl|in|mm)$" AND EXISTS "${root}/${path}")
      file(READ "${root}/${path}" content)
      string(REGEX REPLACE "//[^\n]*" "" content "${content}")
      string(REGEX MATCHALL "(^|[^A-Za-z0-9_])(catch[ \t\r\n]*[(]|__except[ \t\r\n]*[(])" handlers "${content}")
      list(LENGTH handlers count)
    endif()
    set(allowed 0)
    if(DEFINED allowed_${path})
      set(allowed ${allowed_${path}})
    endif()
    if(NOT count EQUAL allowed)
      string(APPEND failures "  ${path}: ${count} catch handlers, ${allowed} allowed\n")
    endif()
  endforeach()
  if(failures)
    message(FATAL_ERROR "Catch handlers differ from tests/catch_sites.cmake. Call application code through "
      "detail::UiState::callApplication; see that file for the boundaries that may catch.\n${failures}")
  endif()
endfunction()
