include(GoogleTest)

foreach(suite IN ITEMS application_calls components field_connection handles snapshots option_nodes removals component_registry sem01)
  set(target "isoduo_${suite}_tests")
  add_executable(${target} tests/${suite}.cpp)
  isoduo_target(${target})
  target_include_directories(${target} PRIVATE src)
  target_link_libraries(${target} PRIVATE isoduo_core isoduo_appearance_web isoduo_gmock_main)
  if(NOT suite MATCHES "^(component_registry|sem01)$")
    target_link_libraries(${target} PRIVATE isoduo_appearance_material)
  endif()
  gtest_discover_tests(${target} PROPERTIES LABELS primary_core)
endforeach()
target_link_libraries(isoduo_removals_tests PRIVATE isoduo_test_probe)
target_link_libraries(isoduo_component_registry_tests PRIVATE isoduo_test_probe)

add_test(NAME component_case_inventory COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${PROJECT_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
  -P "${CMAKE_CURRENT_LIST_DIR}/check_component_case_inventory.cmake")

add_test(NAME component_case_isolation COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${PROJECT_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
  "-DCOMPONENT_TESTS=$<TARGET_FILE:isoduo_components_tests>"
  -P "${CMAKE_CURRENT_LIST_DIR}/component_case_isolation.cmake")
# It runs two cases at a time in a CTest of its own.
set_tests_properties(component_case_isolation PROPERTIES PROCESSORS 2)
