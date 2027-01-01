if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|GNU)$" OR
   NOT ISODUO_BUILD_TESTS OR ISODUO_INSTALL)
  message(FATAL_ERROR "ThreadSanitizer requires a Linux Clang or GCC test build with installation disabled")
endif()

get_cmake_property(build_variables VARIABLES)
foreach(variable IN LISTS build_variables)
  if(variable MATCHES "^CMAKE_(C|CXX|.*LINKER)_FLAGS($|_)" AND
     "${${variable}}" MATCHES "-fsanitize=")
    message(FATAL_ERROR "ThreadSanitizer requires separate sanitizer flags. Remove -fsanitize from ${variable}")
  endif()
endforeach()
add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
add_link_options(-fsanitize=thread)

enable_testing()

# A gtest filter that selects nothing still exits successfully.
function(isoduo_thread_sanitizer_case name)
  set_tests_properties(${name} PROPERTIES TIMEOUT 60 LABELS thread_sanitizer
    ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1:exitcode=66"
    FAIL_REGULAR_EXPRESSION "PASSED  \\] 0 tests" FIXTURES_REQUIRED tsan_runtime)
endfunction()
find_package(Threads REQUIRED)
add_executable(isoduo_tsan_control tests/tsan_control.cpp)
target_compile_features(isoduo_tsan_control PRIVATE cxx_std_20)
target_link_libraries(isoduo_tsan_control PRIVATE Threads::Threads)
foreach(mode IN ITEMS synchronized race)
  add_test(NAME tsan_${mode}
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:isoduo_tsan_control>"
      "-DMODE=${mode}" -P "${CMAKE_CURRENT_LIST_DIR}/ci/CheckThreadSanitizer.cmake")
  set_tests_properties(tsan_${mode} PROPERTIES TIMEOUT 20 LABELS thread_sanitizer
    FIXTURES_SETUP tsan_runtime)
endforeach()
