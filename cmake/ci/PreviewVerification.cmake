cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../CheckSourceText.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/VerificationPlan.cmake")

function(git_read out result)
  execute_process(COMMAND "${GIT_EXECUTABLE}" --no-replace-objects -c core.quotePath=true ${ARGN}
    WORKING_DIRECTORY "${ROOT}" OUTPUT_VARIABLE stdout RESULT_VARIABLE status
    ERROR_QUIET)
  string(REGEX REPLACE "\n$" "" stdout "${stdout}")
  set("${out}" "${stdout}" PARENT_SCOPE)
  set("${result}" "${status}" PARENT_SCOPE)
endfunction()

function(select_preview)
  set(classification full)
  set(documents "")
  set(reason non-pr-event)
  if(NOT EVENT STREQUAL "pull_request")
    return(PROPAGATE classification reason documents)
  endif()

  set(reason comparison-unavailable)
  is_commit_id(valid_base "${BASE}")
  is_commit_id(valid_head "${HEAD}")
  if(NOT git_available OR NOT valid_base OR NOT valid_head)
    return(PROPAGATE classification reason documents)
  endif()
  git_read(shallow result rev-parse --is-shallow-repository)
  if(NOT result STREQUAL "0" OR NOT shallow STREQUAL "false")
    return(PROPAGATE classification reason documents)
  endif()
  git_read(parents result rev-list --parents -1 "${REVISION}")
  if(NOT result STREQUAL "0" OR
     NOT (parents STREQUAL "${REVISION} ${BASE} ${HEAD}" OR REVISION STREQUAL HEAD))
    return(PROPAGATE classification reason documents)
  endif()
  git_read(fork result merge-base --all "${BASE}" "${HEAD}")
  is_commit_id(unique_fork "${fork}")
  if(NOT result STREQUAL "0" OR NOT unique_fork)
    return(PROPAGATE classification reason documents)
  endif()

  # Disabling rename detection represents every move as a deletion and an
  # addition. Raw records let us reject type changes and non-regular files.
  git_read(changes result diff --raw --no-abbrev --no-renames --no-ext-diff
    --no-textconv --ignore-submodules=none "${fork}" "${HEAD}" --)
  if(NOT result STREQUAL "0")
    return(PROPAGATE classification reason documents)
  endif()
  if(changes STREQUAL "")
    set(reason empty-change-set)
    return(PROPAGATE classification reason documents)
  endif()

  # Select the Release archive path on the entire comparison, including
  # deletions. A full fallback on an earlier path must not hide archive work.
  # Git-quoted paths cannot safely be ruled out by the literal path filter.
  if(changes MATCHES "\t\"" OR
     changes MATCHES "\t([.]github/workflows/(release|archives)[.]yml|[.]gitattributes|CMakePresets[.]json|cmake/(SourceRevision[.]cmake|LinuxPresets[.]json|ci/[^/\n]+[.]cmake)|tests/release_decision[.]cmake)(\n|$)")
    set(archive_revision "${HEAD}" PARENT_SCOPE)
  endif()

  # Exact paths reviewed as prose. In particular, third_party/SOURCES.md
  # and the license directory are inputs to the notice and demo checks.
  set(prose_paths
    README.md
    docs/adr/0021-cpp-cmake-and-private-verification.md
    examples/edit_form/README.md
    examples/list_page/README.md
    examples/settings_demo/README.md
    src/BACKEND_MAPPING.md
    tests/uia/README.md)
  set(reason unclassified-change)
  # Refuse records that CMake could interpret as list syntax.
  if(changes MATCHES ";|\\[|\\]|\"")
    return(PROPAGATE classification reason documents)
  endif()
  string(REPLACE "\n" ";" records "${changes}")
  set(changed_documents "")
  set(component_paths button.cpp checkbox.cpp checkbox_state.hpp drawing_area.cpp drawing_area.hpp
    dropdown.cpp dropdown_state.hpp label.cpp list.cpp list_state.hpp navigation_list.cpp
    progress.cpp radio_group.cpp radio_group_state.hpp slider.cpp slider_state.hpp tabs.cpp
    text_field.cpp text_field.hpp text_field_state.cpp text_field_state.hpp)
  set(windows_paths desktop_host.cpp desktop_host.hpp windows_clipboard.cpp fonts.cpp
    uia_provider.cpp uia_provider.hpp)
  set(linux_paths desktop_linux.cpp desktop_linux_test.hpp linux_accessibility.cpp
    linux_accessibility.hpp linux_accessibility_protocol.hpp linux_clipboard.hpp linux_fonts.cpp
    linux_preferences.cpp linux_preferences.hpp linux_wayland.cpp linux_wayland_clipboard.cpp
    linux_wayland_clipboard.hpp linux_wayland_ime.cpp linux_wayland_ime.hpp linux_window.hpp
    linux_x11.cpp linux_x11_clipboard.cpp linux_x11_clipboard.hpp linux_x11_ime.cpp
    linux_x11_ime.hpp renderer_opengl_egl.cpp renderer_opengl_egl.hpp)
  set(impacts "")
  set(analysis_changes "")
  foreach(record IN LISTS records)
    if(NOT record MATCHES "^:(000000|100644) (000000|100644) [0-9a-f]+ [0-9a-f]+ ([AMD])\t([A-Za-z0-9_./-]+)$")
      return(PROPAGATE classification reason documents)
    endif()
    set(status "${CMAKE_MATCH_3}")
    set(path "${CMAKE_MATCH_4}")
    if(path IN_LIST prose_paths)
      if(NOT status STREQUAL "D")
        list(APPEND changed_documents "${path}")
      endif()
      continue()
    elseif(path MATCHES "^src/components/([^/]+)$" AND CMAKE_MATCH_1 IN_LIST component_paths)
      list(APPEND impacts component)
    elseif(path MATCHES "^src/([^/]+)$" AND CMAKE_MATCH_1 IN_LIST windows_paths)
      list(APPEND impacts windows)
    elseif(path MATCHES "^src/([^/]+)$" AND CMAKE_MATCH_1 IN_LIST linux_paths)
      list(APPEND impacts linux)
    elseif(path MATCHES "^src/renderer_opengl[.](cpp|hpp)$")
      list(APPEND impacts opengl)
    elseif(path MATCHES "^src/renderer_vulkan([.](cpp|hpp)|_(draw|frame|present)[.]hpp)$" OR
           path MATCHES "^src/vulkan_shaders/draw([.](frag|vert)|_(frag|vert)[.]inc)$")
      list(APPEND impacts vulkan)
    elseif(path MATCHES "^src/(render|renderer_recovery)[.](cpp|hpp)$" OR
           path STREQUAL "src/renderer.hpp" OR path STREQUAL "src/glyph_atlas.hpp")
      list(APPEND impacts opengl vulkan)
    else()
      return(PROPAGATE classification reason documents)
    endif()
    list(APPEND analysis_changes "${status}:${path}")
  endforeach()
  if(impacts)
    set(classification code)
    list(REMOVE_DUPLICATES impacts)
    list(SORT impacts)
    list(JOIN impacts "+" reason)
  else()
    set(classification prose)
    set(reason recognized-prose)
  endif()
  set(documents "${changed_documents}")
  return(PROPAGATE classification reason documents impacts analysis_changes)
endfunction()

foreach(input IN ITEMS ROOT EVENT REVISION PLAN)
  if(NOT DEFINED "${input}" OR "${${input}}" STREQUAL "")
    message(FATAL_ERROR "Preview requires ${input}")
  endif()
endforeach()
file(REMOVE "${PLAN}")
is_commit_id(valid_revision "${REVISION}")
if(NOT valid_revision)
  message(FATAL_ERROR "Invalid preview revision")
endif()
find_package(Git QUIET)
set(git_available FALSE)
if(GIT_FOUND)
  git_read(checked_out result rev-parse HEAD)
  if(result STREQUAL "0")
    if(NOT checked_out STREQUAL REVISION)
      message(FATAL_ERROR "Checked-out revision ${checked_out} differs from requested revision ${REVISION}")
    endif()
    set(git_available TRUE)
  endif()
endif()
set(archive_revision "")
if(WORKFLOW STREQUAL "Release")
  if(NOT git_available)
    message(FATAL_ERROR "Release requires the checked-out revision")
  endif()
  if(EVENT STREQUAL "pull_request")
    is_commit_id(valid_head "${HEAD}")
    if(NOT valid_head)
      message(FATAL_ERROR "Release archives require the PR head")
    endif()
    set(classification archives)
    set(reason release-pr)
    set(archive_revision "${HEAD}")
  elseif(EVENT STREQUAL "workflow_dispatch" AND REF STREQUAL "refs/heads/main")
    set(classification candidate)
    set(reason release-dispatch)
    set(archive_revision "${REVISION}")
  else()
    message(FATAL_ERROR "Release requires a PR or a manual dispatch on main")
  endif()
else()
  select_preview()
  if(EVENT STREQUAL "pull_request" AND reason STREQUAL "comparison-unavailable")
    is_commit_id(valid_head "${HEAD}")
    if(valid_head)
      set(archive_revision "${HEAD}")
    endif()
  endif()
  if(EVENT STREQUAL "pull_request" AND FORCE_FULL)
    set(classification full)
    set(reason forced-full)
  elseif(EVENT STREQUAL "workflow_dispatch")
    set(reason manual-full)
  endif()
endif()
verification_plan()

# Read raw committed bytes, bypassing checkout filters and line-ending
# conversion. Deleted documents still affect classification.
foreach(path IN LISTS documents)
  set(blob "${PLAN}.blob")
  execute_process(COMMAND "${GIT_EXECUTABLE}" --no-replace-objects cat-file blob "${REVISION}:${path}"
    WORKING_DIRECTORY "${ROOT}" OUTPUT_FILE "${blob}" RESULT_VARIABLE result)
  if(NOT result STREQUAL "0")
    file(REMOVE "${blob}")
    message(FATAL_ERROR "Cannot read changed document ${path} at ${REVISION}")
  endif()
  file(READ "${blob}" hex HEX)
  file(REMOVE "${blob}")
  string(REGEX REPLACE "(..)" "x\\1" bytes "${hex}")
  check_source_text("${path}" "${bytes}" FALSE)
  if(bytes MATCHES "x0dx0a")
    message(SEND_ERROR "${path}: CRLF or mixed endings in the committed document")
  endif()
endforeach()

message(STATUS "${summary}")
if(DEFINED ENV{GITHUB_STEP_SUMMARY} AND NOT "$ENV{GITHUB_STEP_SUMMARY}" STREQUAL "")
  file(APPEND "$ENV{GITHUB_STEP_SUMMARY}" "${summary}")
endif()
