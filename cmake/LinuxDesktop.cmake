find_package(PkgConfig REQUIRED)
find_package(Fontconfig REQUIRED)
pkg_check_modules(ISODUO_LINUX_DESKTOP REQUIRED IMPORTED_TARGET egl>=1.5 x11 x11-xcb xcb wayland-client>=1.22 wayland-egl xkbcommon gio-2.0 pango)
pkg_check_modules(ISODUO_WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.31)
pkg_check_modules(ISODUO_DEMO_GTK QUIET IMPORTED_TARGET gtk+-3.0)
if(TARGET PkgConfig::ISODUO_DEMO_GTK)
  # Keep GTK and its system font libraries in a process without the bundled fonts.
  add_executable(isoduo_settings_recovery_dialog examples/settings_demo/linux_failure_dialog.cpp)
  isoduo_target(isoduo_settings_recovery_dialog)
  target_link_libraries(isoduo_settings_recovery_dialog PRIVATE PkgConfig::ISODUO_DEMO_GTK)
endif()

function(isoduo_linux_settings_recovery target)
  target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/examples/settings_demo/linux_prompt_parent.cpp")
  target_link_libraries(${target} PRIVATE PkgConfig::ISODUO_LINUX_DESKTOP)
  if(TARGET isoduo_settings_recovery_dialog)
    add_dependencies(${target} isoduo_settings_recovery_dialog)
  endif()
endfunction()
pkg_get_variable(wayland_protocols_dir wayland-protocols pkgdatadir)
find_program(wayland_scanner NAMES wayland-scanner REQUIRED)
function(isoduo_wayland_protocol name path)
  set(xml "${wayland_protocols_dir}/${path}")
  set(header "${PROJECT_BINARY_DIR}/generated/${name}-client-protocol.h")
  set(source "${PROJECT_BINARY_DIR}/generated/${name}-protocol.c")
  add_custom_command(OUTPUT "${header}" "${source}"
    COMMAND "${wayland_scanner}" client-header "${xml}" "${header}"
    COMMAND "${wayland_scanner}" private-code "${xml}" "${source}"
    DEPENDS "${xml}" VERBATIM)
  target_sources(isoduo_desktop PRIVATE "${header}" "${source}")
endfunction()
isoduo_wayland_protocol(xdg-shell stable/xdg-shell/xdg-shell.xml)
isoduo_wayland_protocol(text-input-v3 unstable/text-input/text-input-unstable-v3.xml)
isoduo_wayland_protocol(fractional-scale-v1 staging/fractional-scale/fractional-scale-v1.xml)
isoduo_wayland_protocol(viewporter stable/viewporter/viewporter.xml)
target_sources(isoduo_desktop PRIVATE src/desktop_linux.cpp src/linux_x11.cpp src/linux_wayland.cpp
  src/linux_x11_clipboard.cpp src/linux_wayland_clipboard.cpp
  src/linux_x11_ime.cpp src/linux_wayland_ime.cpp
  src/linux_fonts.cpp src/linux_preferences.cpp src/linux_accessibility.cpp src/renderer_opengl_egl.cpp)
target_include_directories(isoduo_desktop PRIVATE "${PROJECT_BINARY_DIR}/generated")
target_link_libraries(isoduo_desktop PRIVATE PkgConfig::ISODUO_LINUX_DESKTOP Fontconfig::Fontconfig)

foreach(appearance web material)
  add_executable(isoduo_edit_form_${appearance} examples/edit_form/main.cpp)
  isoduo_target(isoduo_edit_form_${appearance})
  target_compile_definitions(isoduo_edit_form_${appearance} PRIVATE ISODUO_APPEARANCE_${appearance})
  target_link_libraries(isoduo_edit_form_${appearance} PRIVATE isoduo_edit_form Isoduo::Desktop isoduo_appearance_${appearance})
endforeach()

if(ISODUO_BUILD_TESTS)
  add_executable(isoduo_linux_font_tests tests/linux_fonts.cpp)
  isoduo_target(isoduo_linux_font_tests)
  target_include_directories(isoduo_linux_font_tests PRIVATE src)
  target_link_libraries(isoduo_linux_font_tests PRIVATE Isoduo::Desktop)
  set(font_fixture "${PROJECT_BINARY_DIR}/linux-font-fixture")
  foreach(font Ubuntu-Regular SreeKrushnadevaraya-Regular RobotoFlex-Variable google_symbols_subset_test)
    configure_file("${harfbuzz_SOURCE}/test/subset/data/fonts/${font}.ttf" "${font_fixture}/fonts/${font}.ttf" COPYONLY)
  endforeach()
  configure_file(tests/linux_fonts.conf.in "${font_fixture}/fonts.conf" @ONLY)
  register_host_application_cases(linux_fonts isoduo_linux_font_tests
    ENVIRONMENT "FONTCONFIG_FILE=${font_fixture}/fonts.conf")
  add_test(NAME linux_clipboard_trial_identity COMMAND "${CMAKE_COMMAND}"
    "-DFIXTURE_ROOT=${CMAKE_CURRENT_BINARY_DIR}/linux-clipboard-trial-fixture"
    -P "${PROJECT_SOURCE_DIR}/tests/linux_clipboard_trial.cmake")
  add_executable(isoduo_linux_preferences_tests tests/linux_preferences.cpp)
  isoduo_target(isoduo_linux_preferences_tests)
  target_include_directories(isoduo_linux_preferences_tests PRIVATE src)
  target_link_libraries(isoduo_linux_preferences_tests PRIVATE Isoduo::Desktop PkgConfig::ISODUO_LINUX_DESKTOP)
  register_host_application_cases(linux_preferences isoduo_linux_preferences_tests)

  add_executable(isoduo_linux_desktop_startup_tests tests/linux_desktop_startup.cpp)
  isoduo_target(isoduo_linux_desktop_startup_tests)
  target_link_libraries(isoduo_linux_desktop_startup_tests PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb isoduo_gmock_main)
  add_test(NAME linux_desktop_startup COMMAND isoduo_linux_desktop_startup_tests)

  # Requires a display. Keep it opt-in and runnable on both desktop sessions.
  add_executable(isoduo_linux_desktop_native tests/linux_desktop_native.cpp)
  isoduo_target(isoduo_linux_desktop_native)
  target_include_directories(isoduo_linux_desktop_native PRIVATE src third_party)
  target_link_libraries(isoduo_linux_desktop_native PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb Isoduo::AppearanceMaterial
    PkgConfig::ISODUO_LINUX_DESKTOP)
  add_executable(isoduo_linux_session tests/linux_virtual_session.cpp)
  isoduo_target(isoduo_linux_session)
  add_executable(isoduo_linux_lifecycle tests/linux_window_lifecycle.cpp)
  isoduo_target(isoduo_linux_lifecycle)
  foreach(protocol IN ITEMS x11 wayland)
    foreach(mode IN ITEMS close program wrapper)
      add_test(NAME linux_lifecycle_${protocol}_${mode}
        COMMAND isoduo_linux_session ${protocol} 30 "$<TARGET_FILE:isoduo_linux_lifecycle>"
          "$<TARGET_FILE:isoduo_linux_desktop_native>" ${protocol} ${mode})
      set_tests_properties(linux_lifecycle_${protocol}_${mode} PROPERTIES
        LABELS linux_lifecycle TIMEOUT 40 SKIP_RETURN_CODE 77)
    endforeach()
    add_test(NAME linux_lifecycle_${protocol}_session COMMAND "${CMAKE_COMMAND}"
      "-DSESSION=$<TARGET_FILE:isoduo_linux_session>" "-DBACKEND=${protocol}"
      "-DDRIVER=$<TARGET_FILE:isoduo_linux_lifecycle>" "-DPROBE=$<TARGET_FILE:isoduo_linux_desktop_native>"
      "-DSTARTUP=$<TARGET_FILE:isoduo_linux_desktop_startup_tests>"
      -P "${PROJECT_SOURCE_DIR}/tests/linux_virtual_session.cmake")
    set_tests_properties(linux_lifecycle_${protocol}_session PROPERTIES LABELS linux_lifecycle TIMEOUT 90)
  endforeach()
  include("${CMAKE_CURRENT_LIST_DIR}/LinuxFocusLayoutCases.cmake")
  add_test(NAME linux_focus_layout_report COMMAND "${CMAKE_COMMAND}"
    -P "${PROJECT_SOURCE_DIR}/tests/linux_focus_layout_report.cmake")
  foreach(protocol IN ITEMS x11 wayland)
    foreach(backend IN ITEMS opengl vulkan)
      foreach(mode IN LISTS linuxFocusLayoutCases)
        set(case linux_focus_layout_${protocol}_${backend}_${mode})
        add_test(NAME ${case} COMMAND isoduo_linux_session ${protocol} 35
          "$<TARGET_FILE:isoduo_linux_desktop_native>" ${protocol} ${mode} --render-backend ${backend})
        set_tests_properties(${case} PROPERTIES LABELS linux_focus_layout TIMEOUT 45 SKIP_RETURN_CODE 77)
      endforeach()
    endforeach()
  endforeach()
  add_test(NAME retained_item_painting COMMAND isoduo_linux_desktop_native auto retained-item-painting)
  add_test(NAME desktop_opengl_debug_error_opengl
    COMMAND isoduo_linux_desktop_native auto opengl-debug-error --render-backend opengl)
  set_tests_properties(desktop_opengl_debug_error_opengl PROPERTIES SKIP_RETURN_CODE 77 LABELS opengl TIMEOUT 45)
  foreach(backend IN ITEMS opengl vulkan)
    add_test(NAME drawing_frames_${backend}
      COMMAND isoduo_linux_desktop_native auto frames --render-backend ${backend})
    set_tests_properties(drawing_frames_${backend} PROPERTIES LABELS ${backend} TIMEOUT 45)
    add_test(NAME renderer_fault_sweep_${backend}
      COMMAND isoduo_linux_desktop_native auto fault-sweep --render-backend ${backend})
    set_tests_properties(renderer_fault_sweep_${backend} PROPERTIES LABELS ${backend} TIMEOUT 240)
    add_test(NAME desktop_ui_stop_${backend}
      COMMAND isoduo_linux_desktop_native auto ui-stop --render-backend ${backend})
    set_tests_properties(desktop_ui_stop_${backend} PROPERTIES LABELS ${backend} TIMEOUT 45)
    add_test(NAME desktop_event_dispatch_error_${backend}
      COMMAND isoduo_linux_desktop_native auto event-dispatch-error --render-backend ${backend})
    set_tests_properties(desktop_event_dispatch_error_${backend} PROPERTIES LABELS ${backend} TIMEOUT 45)
    add_test(NAME desktop_layout_retained_${backend}
      COMMAND isoduo_linux_desktop_native auto layout-retained --render-backend ${backend})
    add_test(NAME desktop_layout_initially_invalid_${backend}
      COMMAND isoduo_linux_desktop_native auto layout-initially-invalid --render-backend ${backend})
    add_test(NAME desktop_focus_reveal_${backend}
      COMMAND isoduo_linux_desktop_native auto focus-reveal --render-backend ${backend})
    set_tests_properties(desktop_layout_retained_${backend} desktop_layout_initially_invalid_${backend}
      desktop_focus_reveal_${backend} PROPERTIES LABELS ${backend} TIMEOUT 45)
    foreach(callback IN ITEMS page post close renderer first-cause)
      set(case desktop_application_exception_${callback}_${backend})
      add_test(NAME ${case} COMMAND isoduo_linux_desktop_native auto ${callback}-exception --render-backend ${backend})
      set_tests_properties(${case} PROPERTIES LABELS ${backend} TIMEOUT 45)
      if(NOT ISODUO_REQUIRE_VULKAN_TESTS)
        set_tests_properties(${case} PROPERTIES SKIP_RETURN_CODE 77)
      endif()
    endforeach()
    if(NOT ISODUO_REQUIRE_VULKAN_TESTS)
      set_tests_properties(renderer_fault_sweep_${backend} drawing_frames_${backend} desktop_ui_stop_${backend}
        desktop_event_dispatch_error_${backend} desktop_layout_retained_${backend} desktop_layout_initially_invalid_${backend}
        desktop_focus_reveal_${backend} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
  endforeach()
  add_executable(isoduo_linux_desktop_input tests/linux_desktop_input.cpp)
  isoduo_target(isoduo_linux_desktop_input)
  target_include_directories(isoduo_linux_desktop_input PRIVATE src)
  target_link_libraries(isoduo_linux_desktop_input PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb Isoduo::AppearanceMaterial)
  add_executable(isoduo_linux_render_verify tests/linux_render_verify.cpp)
  isoduo_target(isoduo_linux_render_verify)
  target_include_directories(isoduo_linux_render_verify PRIVATE src)
  target_link_libraries(isoduo_linux_render_verify PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb Isoduo::AppearanceMaterial
    isoduo_edit_form isoduo_settings_demo)
  add_executable(isoduo_linux_render_verify_args_tests tests/linux_render_verify_args.cpp)
  isoduo_target(isoduo_linux_render_verify_args_tests)
  target_include_directories(isoduo_linux_render_verify_args_tests PRIVATE src)
  target_link_libraries(isoduo_linux_render_verify_args_tests PRIVATE Isoduo::Desktop)
  register_host_application_cases(linux_render_verify_args isoduo_linux_render_verify_args_tests)
  add_executable(isoduo_linux_demo_perf tests/linux_demo_perf.cpp)
  isoduo_target(isoduo_linux_demo_perf)
  target_include_directories(isoduo_linux_demo_perf PRIVATE src)
  target_link_libraries(isoduo_linux_demo_perf PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb
    Isoduo::AppearanceMaterial isoduo_settings_demo isoduo_settings_demo_about)
  add_test(NAME linux_demo_perf_report COMMAND "${CMAKE_COMMAND}"
    "-DVERIFY=$<TARGET_FILE:isoduo_linux_demo_perf>" -P "${PROJECT_SOURCE_DIR}/tests/linux_demo_perf_report.cmake")
  add_executable(isoduo_linux_text_geometry tests/linux_text_geometry.cpp)
  isoduo_target(isoduo_linux_text_geometry)
  target_include_directories(isoduo_linux_text_geometry PRIVATE src)
  target_link_libraries(isoduo_linux_text_geometry PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb)
  add_executable(isoduo_linux_clipboard_native tests/linux_clipboard_native.cpp)
  isoduo_target(isoduo_linux_clipboard_native)
  target_include_directories(isoduo_linux_clipboard_native PRIVATE src)
  target_link_libraries(isoduo_linux_clipboard_native PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb)
  add_executable(isoduo_linux_clipboard_transfer tests/linux_clipboard_transfer.cpp)
  isoduo_target(isoduo_linux_clipboard_transfer)
  target_link_libraries(isoduo_linux_clipboard_transfer PRIVATE PkgConfig::ISODUO_LINUX_DESKTOP)
  foreach(protocol IN ITEMS x11 wayland)
    foreach(scenario IN ITEMS plain rich text-only large truncated)
      set(case linux_clipboard_transfer_${protocol}_${scenario})
      add_test(NAME ${case}
        COMMAND isoduo_linux_session ${protocol} 30 "$<TARGET_FILE:isoduo_linux_clipboard_transfer>"
          "$<TARGET_FILE:isoduo_linux_clipboard_native>" ${protocol} ${scenario})
      set_tests_properties(${case} PROPERTIES LABELS linux_clipboard_transfer TIMEOUT 40 SKIP_RETURN_CODE 77)
    endforeach()
  endforeach()

  add_executable(isoduo_linux_accessibility_host tests/linux_accessibility_host.cpp)
  isoduo_target(isoduo_linux_accessibility_host)
  target_include_directories(isoduo_linux_accessibility_host PRIVATE src)
  target_link_libraries(isoduo_linux_accessibility_host PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb PkgConfig::ISODUO_LINUX_DESKTOP)
  find_program(ISODUO_DBUS_RUN_SESSION dbus-run-session)
  add_test(NAME linux_atspi_inventory COMMAND "${CMAKE_COMMAND}"
    -P "${PROJECT_SOURCE_DIR}/tests/linux_atspi_inventory.cmake")
  if(ISODUO_LINUX_SANITIZERS AND NOT ISODUO_DBUS_RUN_SESSION)
    message(FATAL_ERROR "Linux sanitizer coverage requires dbus-run-session for AT-SPI")
  endif()
  if(ISODUO_DBUS_RUN_SESSION)
    add_executable(isoduo_linux_accessibility_client tests/linux_accessibility_client.cpp)
    isoduo_target(isoduo_linux_accessibility_client)
    target_link_libraries(isoduo_linux_accessibility_client PRIVATE PkgConfig::ISODUO_LINUX_DESKTOP)
    foreach(protocol IN ITEMS x11 wayland)
      foreach(scenario IN ITEMS text menu replacement missing unavailable)
        set(session_bus "${ISODUO_DBUS_RUN_SESSION}" --)
        if(scenario STREQUAL "unavailable")
          unset(session_bus)
        endif()
        add_test(NAME linux_atspi_${protocol}_${scenario}
          COMMAND isoduo_linux_session ${protocol} 30 ${session_bus}
            "$<TARGET_FILE:isoduo_linux_accessibility_client>"
            "$<TARGET_FILE:isoduo_linux_accessibility_host>" ${protocol} ${scenario})
        set_tests_properties(linux_atspi_${protocol}_${scenario} PROPERTIES
          LABELS linux_atspi TIMEOUT 40 SKIP_RETURN_CODE 77)
      endforeach()
    endforeach()
    add_test(NAME desktop_atspi_handler_failure COMMAND "${ISODUO_DBUS_RUN_SESSION}" --
      $<TARGET_FILE:isoduo_linux_accessibility_host> atspi-handler-failure)
    set_tests_properties(desktop_atspi_handler_failure PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
    add_test(NAME desktop_atspi_after_free COMMAND "${ISODUO_DBUS_RUN_SESSION}" --
      $<TARGET_FILE:isoduo_linux_accessibility_host> atspi-after-free)
    set_tests_properties(desktop_atspi_after_free PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    # A destroyed-in-callback use-after-free is silent in a normal build. These cases only fail under ASan or valgrind.
    foreach(entry introspect flush event)
      add_test(NAME desktop_atspi_destroyed_in_${entry} COMMAND "${ISODUO_DBUS_RUN_SESSION}" --
        $<TARGET_FILE:isoduo_linux_accessibility_host> atspi-destroyed-in-callback ${entry})
      set_tests_properties(desktop_atspi_destroyed_in_${entry} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
      if(ISODUO_LINUX_SANITIZERS)
        set_tests_properties(desktop_atspi_destroyed_in_${entry} PROPERTIES
          LABELS linux_sanitizers ENVIRONMENT "${isoduo_sanitizer_environment}")
      endif()
    endforeach()
  endif()
  # Opens a native window: run it in a GNOME Wayland or Xfce Xorg session.
  add_executable(isoduo_desktop_post_tests tests/desktop_post.cpp)
  isoduo_target(isoduo_desktop_post_tests)
  target_link_libraries(isoduo_desktop_post_tests PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb isoduo_gmock_main)
  if(ISODUO_THREAD_SANITIZER)
    # Both cases call Desktop::post from a worker thread, under a private X server.
    foreach(entry post_to_ui_thread:postedWorkRunsOnTheDesktopThread
                  post_rejection_from_worker:emptyWorkerPostRejection)
      string(REPLACE ":" ";" entry "${entry}")
      list(GET entry 0 name)
      list(GET entry 1 case)
      add_test(NAME tsan_${name} COMMAND "${CMAKE_COMMAND}"
        "-DPROGRAM=$<TARGET_FILE:isoduo_desktop_post_tests>"
        "-DARGUMENT=--gtest_filter=DesktopPost.${case}" -P "${PROJECT_SOURCE_DIR}/tests/xvfb_session.cmake")
      isoduo_thread_sanitizer_case(tsan_${name})
      # Without a session bus there is no accessibility bridge. Its GDBus thread lives in an
      # uninstrumented GLib, where ThreadSanitizer cannot see the locks and reports false races.
      # llvmpipe's raster threads run inside uninstrumented Mesa and cause the same false
      # reports, so render on the calling thread.
      set_property(TEST tsan_${name} APPEND PROPERTY ENVIRONMENT
        "DBUS_SESSION_BUS_ADDRESS=disabled:" "LP_NUM_THREADS=0")
    endforeach()
  endif()
  add_executable(isoduo_linux_failure_prompt tests/linux_failure_prompt.cpp)
  isoduo_target(isoduo_linux_failure_prompt)
  target_include_directories(isoduo_linux_failure_prompt PRIVATE src)
  target_link_libraries(isoduo_linux_failure_prompt PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb isoduo_settings_demo)
  isoduo_linux_settings_recovery(isoduo_linux_failure_prompt)
endif()
if(ISODUO_BUILD_TESTS)
  add_executable(isoduo_wayland_frame tests/wayland_frame.cpp)
  isoduo_target(isoduo_wayland_frame)
  target_include_directories(isoduo_wayland_frame PRIVATE src)
  target_link_libraries(isoduo_wayland_frame PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb PkgConfig::ISODUO_LINUX_DESKTOP)
  # Needs no compositor: it plays one by calling the text-input-v3 listener by hand.
  add_executable(isoduo_wayland_ime_tests tests/wayland_ime.cpp)
  isoduo_target(isoduo_wayland_ime_tests)
  target_include_directories(isoduo_wayland_ime_tests PRIVATE src "${PROJECT_BINARY_DIR}/generated")
  target_link_libraries(isoduo_wayland_ime_tests PRIVATE isoduo_desktop isoduo_appearance_web PkgConfig::ISODUO_LINUX_DESKTOP)
  register_host_application_cases(wayland_ime isoduo_wayland_ime_tests)
  # Needs no X server: its definitions of the XIM functions take the place of libX11's.
  add_executable(isoduo_x11_ime_tests tests/x11_ime.cpp)
  isoduo_target(isoduo_x11_ime_tests)
  target_include_directories(isoduo_x11_ime_tests PRIVATE src)
  target_link_libraries(isoduo_x11_ime_tests PRIVATE isoduo_desktop isoduo_appearance_web PkgConfig::ISODUO_LINUX_DESKTOP)
  register_host_application_cases(x11_ime isoduo_x11_ime_tests)
  add_executable(isoduo_linux_key_tests tests/linux_keys.cpp)
  isoduo_target(isoduo_linux_key_tests)
  target_include_directories(isoduo_linux_key_tests PRIVATE src)
  target_link_libraries(isoduo_linux_key_tests PRIVATE isoduo_desktop PkgConfig::ISODUO_LINUX_DESKTOP)
  register_host_application_cases(linux_keys isoduo_linux_key_tests)
  # Runs in its own Xvfb server. Without xvfb-run the test fails; it is never skipped.
  add_executable(isoduo_linux_x11_event_tests tests/linux_x11_events.cpp)
  isoduo_target(isoduo_linux_x11_event_tests)
  target_include_directories(isoduo_linux_x11_event_tests PRIVATE src)
  target_link_libraries(isoduo_linux_x11_event_tests PRIVATE isoduo_desktop PkgConfig::ISODUO_LINUX_DESKTOP isoduo_gmock_main)
  add_test(NAME linux_x11_events COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=$<TARGET_FILE:isoduo_linux_x11_event_tests>" -P "${PROJECT_SOURCE_DIR}/tests/xvfb_session.cmake")
  set_tests_properties(linux_x11_events PROPERTIES TIMEOUT 60)
  # Needs no compositor: the test serves the globals and sends the events itself. It skips nothing.
  pkg_check_modules(ISODUO_WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
  add_executable(isoduo_wayland_window_tests tests/wayland_window.cpp)
  isoduo_target(isoduo_wayland_window_tests)
  foreach(protocol IN ITEMS xdg-shell:stable/xdg-shell/xdg-shell.xml text-input-v3:unstable/text-input/text-input-unstable-v3.xml
      fractional-scale-v1:staging/fractional-scale/fractional-scale-v1.xml viewporter:stable/viewporter/viewporter.xml)
    string(REPLACE ":" ";" protocol "${protocol}")
    list(GET protocol 0 name)
    list(GET protocol 1 path)
    set(header "${PROJECT_BINARY_DIR}/generated/${name}-server-protocol.h")
    add_custom_command(OUTPUT "${header}"
      COMMAND "${wayland_scanner}" server-header "${wayland_protocols_dir}/${path}" "${header}"
      DEPENDS "${wayland_protocols_dir}/${path}" VERBATIM)
    target_sources(isoduo_wayland_window_tests PRIVATE "${header}")
  endforeach()
  target_include_directories(isoduo_wayland_window_tests PRIVATE src "${PROJECT_BINARY_DIR}/generated")
  target_link_libraries(isoduo_wayland_window_tests PRIVATE isoduo_desktop isoduo_appearance_web
    PkgConfig::ISODUO_LINUX_DESKTOP PkgConfig::ISODUO_WAYLAND_SERVER)
  register_host_application_cases(wayland_window isoduo_wayland_window_tests
    TIMEOUT 60)
  # Needs no compositor either: the same fixture serves the data device.
  add_executable(isoduo_wayland_clipboard_event_tests tests/wayland_clipboard_events.cpp)
  isoduo_target(isoduo_wayland_clipboard_event_tests)
  foreach(protocol IN ITEMS xdg-shell text-input-v3 fractional-scale-v1 viewporter)
    target_sources(isoduo_wayland_clipboard_event_tests PRIVATE "${PROJECT_BINARY_DIR}/generated/${protocol}-server-protocol.h")
  endforeach()
  target_include_directories(isoduo_wayland_clipboard_event_tests PRIVATE src "${PROJECT_BINARY_DIR}/generated")
  target_link_libraries(isoduo_wayland_clipboard_event_tests PRIVATE isoduo_desktop isoduo_appearance_web
    PkgConfig::ISODUO_LINUX_DESKTOP PkgConfig::ISODUO_WAYLAND_SERVER)
  # Both test programs compile the generated headers; generate them once, before either.
  add_dependencies(isoduo_wayland_clipboard_event_tests isoduo_wayland_window_tests)
  register_host_application_cases(wayland_clipboard_events isoduo_wayland_clipboard_event_tests
    TIMEOUT 60)
  # Two X11 connections in their own Xvfb server, never the desktop's clipboard. Never skipped.
  add_executable(isoduo_linux_x11_clipboard_event_tests tests/linux_x11_clipboard_events.cpp)
  isoduo_target(isoduo_linux_x11_clipboard_event_tests)
  target_include_directories(isoduo_linux_x11_clipboard_event_tests PRIVATE src)
  target_link_libraries(isoduo_linux_x11_clipboard_event_tests PRIVATE isoduo_desktop PkgConfig::ISODUO_LINUX_DESKTOP isoduo_gmock_main)
  add_test(NAME linux_x11_clipboard_events COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=$<TARGET_FILE:isoduo_linux_x11_clipboard_event_tests>" -P "${PROJECT_SOURCE_DIR}/tests/xvfb_session.cmake")
  set_tests_properties(linux_x11_clipboard_events PROPERTIES TIMEOUT 60)
  # The desktop host presents each clipboard result by itself. One program, one test per backend: X11 in an Xvfb server
  # of its own, Wayland against the fixture compositor. Both present through software rendering. Never skipped.
  add_executable(isoduo_linux_clipboard_repaint_tests tests/linux_clipboard_repaint.cpp)
  isoduo_target(isoduo_linux_clipboard_repaint_tests)
  foreach(protocol IN ITEMS xdg-shell text-input-v3 fractional-scale-v1 viewporter)
    target_sources(isoduo_linux_clipboard_repaint_tests PRIVATE "${PROJECT_BINARY_DIR}/generated/${protocol}-server-protocol.h")
  endforeach()
  target_include_directories(isoduo_linux_clipboard_repaint_tests PRIVATE src "${PROJECT_BINARY_DIR}/generated")
  target_link_libraries(isoduo_linux_clipboard_repaint_tests PRIVATE isoduo_desktop isoduo_appearance_web
    PkgConfig::ISODUO_LINUX_DESKTOP PkgConfig::ISODUO_WAYLAND_SERVER)
  add_dependencies(isoduo_linux_clipboard_repaint_tests isoduo_wayland_window_tests)
  add_test(NAME linux_x11_clipboard_repaint COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=$<TARGET_FILE:isoduo_linux_clipboard_repaint_tests>" -DARGUMENT=x11
    -P "${PROJECT_SOURCE_DIR}/tests/xvfb_session.cmake")
  add_test(NAME wayland_clipboard_repaint COMMAND isoduo_linux_clipboard_repaint_tests wayland)
  set_tests_properties(wayland_clipboard_repaint PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1")
  set_tests_properties(linux_x11_clipboard_repaint wayland_clipboard_repaint PROPERTIES TIMEOUT 60)
endif()
