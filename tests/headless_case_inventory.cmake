cmake_minimum_required(VERSION 3.25)

file(STRINGS "${INVENTORY}" crosswalk)
if(DEFINED ADDITIONS)
  file(STRINGS "${ADDITIONS}" additions)
  # Cases introduced after the migration inventories were frozen.
  list(APPEND crosswalk ${additions}
    "layout.measurement_does_not_publish_reopened_dropdown\tAll\tMeasurement does not publish an interrupted dropdown opening"
    "pointer_routing.press_does_not_arm_a_replacement_list_item\tAll\tpress does not arm a replacement list item"
    "animation.disabling_during_a_slider_press_ends_the_drag\tAll\tDisabling during a slider press ends the drag"
    "context_menu.captured_menu_command_keeps_its_popup\tAll\tCaptured menu command keeps its popup"
    "context_menu.command_can_reopen_after_close\tAll\tCommand can reopen after close"
    "context_menu.clipboard_disables_menu_target\tAll\tClipboard disables menu target"
    "list_page.focusUsesReplacementSelection\tAll\tFocus uses replacement selection"
    "list_page.focusFallsBackForUnusableReplacementSelection\tAll\tFocus falls back for unusable replacement selections"
    "navigation.blurDisablesDestination\tAll\tBlur disables the destination"
    "navigation.pageCallbackReplacesItself\tAll\tPage callback replaces itself"
    "navigation.dialogBlurDisablesInitialFocus\tAll\tDialog blur disables initial focus"
    "navigation.stopDuringDialogSettlementSuppressesResult\tAll\tStop during dialog settlement suppresses result")
  foreach(name IN ITEMS
      drawing_measurement_keeps_requested_text
      drawing_measurement_stops_before_more_callbacks
      palette_retires_drawing_area
      running_frame_keeps_original_callback)
    list(APPEND crosswalk "drawing_area.${name}\tAll\t${name}")
  endforeach()
  foreach(name IN ITEMS
      cut_rechecks_selection_after_clipboard_write
      paste_rechecks_intent_after_clipboard_reads
      rich_writer_accepts_only_submitted_styles
      failed_clipboard_start_preserves_nested_request
      cursor_relayout_preserves_nested_editing
      measurement_does_not_settle_obsolete_styled_lines
      clipboard_continuation_rechecks_read_only
      source_read_keeps_nested_draft_and_latest_value
      completed_text_write_survives_notification_failure)
    list(APPEND crosswalk "richtext.${name}\tAll\t${name}")
  endforeach()
  foreach(name IN ITEMS
      callback_layout_pass_yields_with_an_invalidation
      canceling_during_pause_keeps_redraw
      caret_move_during_a_callback_uses_current_lines
      changed_page_admits_a_waiting_request_at_dispatch
      deferred_paint_keeps_redraw_and_continuation
      delayed_paint_uses_current_layout_and_original_time
      failed_callback_cancels_only_its_continuation
      hidden_window_resumes_with_fresh_time
      minimized_window_resumes_with_current_geometry
      native_paint_refreshes_external_page_state
      nested_paint_leaves_one_handoff
      occluded_window_resumes_with_fresh_time
      ready_callback_lays_out_before_and_after_dispatch
      relayout_from_inside_the_page_does_not_recurse
      renderer_rebuild_discards_unfinished_time
      renderer_recovery_waits_for_visibility
      request_made_by_paint_layout_runs_next_frame
      source_read_retires_a_component_from_the_frame
      stop_discards_an_unfinished_frame_and_requests
      stop_during_initial_layout_skips_dispatch
      stopped_frame_leaves_independent_session_running
      thrown_callback_skips_later_callbacks_and_layout
      transition_lays_out_once_across_dispatch_and_paint)
    list(APPEND crosswalk "host_session_frame.${name}\tDesktop\t${name}")
  endforeach()
endif()
set(expected)
set(suites)
foreach(row IN LISTS crosswalk)
  if(NOT row MATCHES "^([^\t]+)\t(All|Linux|Desktop|WindowsDesktop)\t.+$")
    message(FATAL_ERROR "Invalid headless case inventory row: ${row}")
  endif()
  set(case_name "${CMAKE_MATCH_1}")
  set(scope "${CMAKE_MATCH_2}")
  string(REGEX MATCH "^[^.]+[.]" suite "${case_name}")
  list(APPEND suites "${suite}")
  if(scope STREQUAL "All" OR (scope STREQUAL "Linux" AND TARGET_SYSTEM STREQUAL "Linux") OR
      (scope STREQUAL "Desktop" AND DESKTOP) OR
      (scope STREQUAL "WindowsDesktop" AND DESKTOP AND TARGET_SYSTEM STREQUAL "Windows"))
    if(case_name IN_LIST expected)
      message(FATAL_ERROR "Duplicate expected case: ${case_name}")
    endif()
    list(APPEND expected "${case_name}")
  endif()
endforeach()

list(REMOVE_DUPLICATES suites)
execute_process(
  COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}"
    --show-only=json-v1
  OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
string(JSON count LENGTH "${inventory}" tests)
set(actual)
if(count GREATER 0)
  math(EXPR last "${count} - 1")
  foreach(index RANGE ${last})
    string(JSON name GET "${inventory}" tests "${index}" name)
    string(REGEX REPLACE "^([^.]+).*$" "\\1." suite "${name}")
    if(suite IN_LIST suites)
      if(name IN_LIST actual)
        message(FATAL_ERROR "Duplicate discovered case: ${name}")
      endif()
      list(APPEND actual "${name}")
    endif()
  endforeach()
endif()
list(SORT expected)
list(SORT actual)
if(NOT expected OR NOT expected STREQUAL actual)
  set(missing ${expected})
  set(unexpected ${actual})
  if(actual)
    list(REMOVE_ITEM missing ${actual})
  endif()
  if(expected)
    list(REMOVE_ITEM unexpected ${expected})
  endif()
  message(FATAL_ERROR "Headless inventory mismatch (${count} discovered). Missing: ${missing}. Unexpected: ${unexpected}.")
endif()
