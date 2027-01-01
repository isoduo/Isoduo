cmake_minimum_required(VERSION 3.25)

# Tests which open a window, take focus or use the desktop's clipboard share one
# desktop, so CTest must never overlap two of them. This reads what CTest will
# run, including discovered cases. It classifies by the programs a test starts,
# not by the name pattern which sets RUN_SERIAL in CMakeLists.txt.
# It reads the test command only, so a script which finds its own window program
# is not recognized. Pass such a program to the script as an argument.

# Programs which open no window on the desktop. A new program belongs here only
# if every test starting it is windowless; otherwise set RUN_SERIAL on its tests.
set(windowless_programs
  # Headless suites.
  animation_tests appearance_adaptation_tests application_calls_tests button_tests
  component_registry_tests components_tests context_menu_tests diagnostic_queue_tests
  diagnostics_tests drawing_area_tests edit_form_tests error_lines_tests
  field_connection_tests focus_ring_tests handles_tests host_claim_tests
  host_session_tests host_session_frame_tests host_session_ime_recovery_tests
  host_session_pointer_tests host_session_scrolling_tests hover_tests justify_tests
  layout_tests list_page_tests multiline_tests navigation_tests option_nodes_tests
  outline_tests palette_override_tests pointer_routing_tests public_api_failure_tests
  public_core_contract_tests removals_tests richtext_tests sem01_tests
  serialized_contract_tests settings_demo_tests settings_persistence_tests
  snapshots_tests subscription_termination_tests testing_replay_tests tests
  testing_pointer_tests testing_trace_tests
  text_field_adaptation_tests text_flow_tests text_tests tick_wait_tests
  vertical_tests vertical_text_tests word_select_tests
  # Tools and measurements.
  component_benchmark component_benchmark_allocations component_workloads perf_tests
  render_tests vulkan_shader_data
  # Stands in for static analysis where clang-tidy is missing.
  skip_identifier_naming
  # Font discovery, debugger output and faked window functions.
  font_oracle user_font_trial windows_diagnostic_output axe_windows_activation
  # A private, noninteractive window station with its own clipboard.
  clipboard_contract_tests
  # Linux: no display, or a fixture in place of the compositor.
  linux_desktop_startup_tests linux_font_tests linux_preferences_tests linux_key_tests
  linux_render_verify_args_tests linux_demo_perf x11_ime_tests wayland_ime_tests
  wayland_window_tests wayland_clipboard_event_tests)
# Windowless modes of programs which otherwise open windows.
set(windowless_tests perf_report_only_setup tooltip_lookup option_focus_report
  axe_windows_demo_states vulkan_offscreen settings_startup_linux wayland_clipboard_repaint
  desktop_atspi_after_free desktop_atspi_destroyed_in_introspect
  desktop_atspi_destroyed_in_flush desktop_atspi_destroyed_in_event)
# Linux runners which give their program a display of its own.
set(private_display "(^|[/\\\\=])(isoduo_linux_session|xvfb_session[.]cmake|linux_virtual_session[.]cmake)$")

set(ctest "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -C "${CONFIG}" --show-only=json-v1)
set(window_tests 0)
set(total 0)
set(first 1)
# Every JSON read parses the whole document, so list a hundred tests at a time.
while(TRUE)
  math(EXPR end "${first} + 99")
  execute_process(COMMAND ${ctest} -I ${first},${end} OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
  string(JSON count LENGTH "${inventory}" tests)
  if(count EQUAL 0)
    break()
  endif()
  math(EXPR total "${total} + ${count}")
  math(EXPR first "${end} + 1")
  math(EXPR last "${count} - 1")
  foreach(index RANGE ${last})
    string(JSON test GET "${inventory}" tests ${index})
    string(JSON name GET "${test}" name)
    string(JSON arguments ERROR_VARIABLE unbuilt LENGTH "${test}" command)
    if(unbuilt)
      message(SEND_ERROR "${name} has no command: build every test program first")
      continue()
    endif()
    set(opens FALSE)
    set(private FALSE)
    math(EXPR last_argument "${arguments} - 1")
    foreach(position RANGE ${last_argument})
      string(JSON argument GET "${test}" command ${position})
      if(argument MATCHES "${private_display}")
        set(private TRUE)
      elseif(argument MATCHES "(^|[/\\\\])isoduo_([A-Za-z0-9_]+)([.]exe)?$")
        if(NOT CMAKE_MATCH_2 IN_LIST windowless_programs)
          set(opens TRUE)
        endif()
      endif()
    endforeach()
    if(private OR name IN_LIST windowless_tests)
      set(opens FALSE)
    endif()

    set(serial FALSE)
    string(JSON properties ERROR_VARIABLE none LENGTH "${test}" properties)
    if(NOT none AND properties GREATER 0)
      math(EXPR last_property "${properties} - 1")
      foreach(position RANGE ${last_property})
        string(JSON property GET "${test}" properties ${position} name)
        if(property STREQUAL "RUN_SERIAL")
          string(JSON serial GET "${test}" properties ${position} value)
        endif()
      endforeach()
    endif()

    if(opens)
      math(EXPR window_tests "${window_tests} + 1")
      if(NOT serial)
        message(SEND_ERROR "${name} can open a window and lacks RUN_SERIAL")
      endif()
    elseif(serial)
      message(SEND_ERROR "${name} opens no window and must stay parallel")
    endif()
  endforeach()
endwhile()
if(window_tests EQUAL 0)
  message(SEND_ERROR "No window test found in ${BUILD_DIR}")
endif()
message(STATUS "${window_tests} of ${total} tests open a window")
