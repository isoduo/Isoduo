set(googletest_archive "${PROJECT_SOURCE_DIR}/third_party/googletest.tar.gz")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${googletest_archive}")
file(SHA256 "${googletest_archive}" digest)
if(NOT digest STREQUAL "745c55415660044610f7fcd3af7a6420d5de16a7dbb9ebfe2e131275676232be")
  message(FATAL_ERROR "googletest.tar.gz source checksum mismatch: got ${digest}")
endif()

# Build the upstream amalgamations with the same C++ standard, runtime and
# Debug iterator ABI as the tests. Do not import upstream install rules.
set(root "googletest-52eb8108c5bdec04579160ae17225d66034bd723")
set(sources "${PROJECT_BINARY_DIR}/sources")
file(ARCHIVE_EXTRACT INPUT "${googletest_archive}" DESTINATION "${sources}" PATTERNS
  "${root}/LICENSE" "${root}/googletest/include/*" "${root}/googletest/src/*"
  "${root}/googlemock/include/*" "${root}/googlemock/src/*")
set(gtest "${sources}/${root}/googletest")
set(gmock "${sources}/${root}/googlemock")
add_library(isoduo_gmock_main STATIC "${gtest}/src/gtest-all.cc"
  "${gmock}/src/gmock-all.cc" "${gmock}/src/gmock_main.cc")
isoduo_target(isoduo_gmock_main)
target_include_directories(isoduo_gmock_main SYSTEM
  PUBLIC "${gtest}/include" "${gmock}/include" PRIVATE "${gtest}" "${gmock}")
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(isoduo_gmock_main PUBLIC Threads::Threads)
endif()

include(GoogleTest)
add_executable(isoduo_button_tests tests/button.cpp)
isoduo_target(isoduo_button_tests)
target_include_directories(isoduo_button_tests PRIVATE src)
target_link_libraries(isoduo_button_tests PRIVATE Isoduo::Core isoduo_gmock_main)
gtest_discover_tests(isoduo_button_tests PROPERTIES LABELS primary_core)
