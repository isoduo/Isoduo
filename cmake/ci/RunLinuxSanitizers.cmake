cmake_minimum_required(VERSION 3.25)

include("${BUILD_DIR}/SanitizerEnvironment.cmake")
set(CONFIGURATION linux-clang-sanitizers)
set(GROUP sanitizers)
set(LABEL "^(primary_core|linux_sanitizers)$")
set(REQUIRED_LABEL "^primary_core$")
set(REQUIRED_CASES
  core_regressions
  sanitizer_probe_address
  sanitizer_probe_undefined
  sanitizer_probe_leak
  desktop_atspi_destroyed_in_introspect
  desktop_atspi_destroyed_in_flush
  desktop_atspi_destroyed_in_event)
include("${CMAKE_CURRENT_LIST_DIR}/RunCTestReport.cmake")
