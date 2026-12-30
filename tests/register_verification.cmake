# Both preview fixtures create their own history, even in source archives.
# The planner fixture uses git switch, introduced in Git 2.23.
find_package(Git 2.23 QUIET)
if(Git_FOUND)
  add_test(NAME verification_preview COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/verification_preview.cmake")
elseif("$ENV{CI}")
  message(FATAL_ERROR "Git 2.23 or later is required for the CI preview fixtures")
else()
  message(STATUS "Omitting preview fixtures because Git 2.23 or later is unavailable")
endif()
add_test(NAME trial_workflows COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/trial_workflows.cmake")
add_test(NAME verification_verdict COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/verification_verdict.cmake")
add_test(NAME verification_comparison COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/verification_comparison.cmake")
add_test(NAME linux_renderer_session_report COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}" -P "${PROJECT_SOURCE_DIR}/cmake/ci/TestLinuxRendererSessionReport.cmake")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ISODUO_BUILD_DESKTOP)
  add_test(NAME linux_display_independent COMMAND "${CMAKE_COMMAND}"
    -P "${CMAKE_CURRENT_LIST_DIR}/linux_display_independent.cmake")
endif()
add_test(NAME default_settings_trial_result COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/default_settings_trial.cmake")
add_test(NAME candidate_uia_inventory COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/uia_stress_inventory.cmake")
if(WIN32)
  add_test(NAME candidate_uia_admission COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/uia_stress_admission.cmake")
endif()

add_test(NAME clipboard_candidate_fixtures COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/clipboard_candidate.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/register_clang_tidy.cmake")
