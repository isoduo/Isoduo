if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
    OR NOT ISODUO_BUILD_TESTS OR NOT ISODUO_BUILD_DESKTOP)
  message(FATAL_ERROR "Unsupported sanitizer configuration: requires Linux Clang, tests and desktop")
endif()

string(REGEX MATCH "^[0-9]+" clang_major "${CMAKE_CXX_COMPILER_VERSION}")
find_program(ISODUO_LLVM_SYMBOLIZER NAMES llvm-symbolizer "llvm-symbolizer-${clang_major}"
  HINTS "/usr/lib/llvm-${clang_major}/bin" REQUIRED)

set(sanitizers -fsanitize=address,undefined,leak)
add_compile_options(${sanitizers} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
add_link_options(${sanitizers})

set(isoduo_sanitizer_environment
  "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:exitcode=1:external_symbolizer_path=${ISODUO_LLVM_SYMBOLIZER}"
  "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:exitcode=1:external_symbolizer_path=${ISODUO_LLVM_SYMBOLIZER}"
  "LSAN_OPTIONS=exitcode=1")

file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/SanitizerEnvironment.cmake"
  CONTENT "set(CTEST_ENVIRONMENT [==[@isoduo_sanitizer_environment@]==])\n" @ONLY)

function(isoduo_register_sanitizer_probes)
  find_package(Threads REQUIRED)
  add_executable(isoduo_linux_sanitizer_probe tests/linux_sanitizer_probe.cpp)
  target_compile_features(isoduo_linux_sanitizer_probe PRIVATE cxx_std_20)
  target_compile_options(isoduo_linux_sanitizer_probe PRIVATE -O0)
  target_link_libraries(isoduo_linux_sanitizer_probe PRIVATE Threads::Threads)
  set(address_pattern "AddressSanitizer: heap-buffer-overflow")
  set(undefined_pattern "runtime error: signed integer overflow")
  set(leak_pattern "LeakSanitizer: detected memory leaks")
  foreach(detector address undefined leak)
    add_test(NAME sanitizer_probe_${detector}
      COMMAND "${CMAKE_COMMAND}" "-DPROBE=$<TARGET_FILE:isoduo_linux_sanitizer_probe>"
        "-DDETECTOR=${detector}" "-DEXPECTED=${${detector}_pattern}"
        -P "${PROJECT_SOURCE_DIR}/tests/linux_sanitizer_probe.cmake")
    set_tests_properties(sanitizer_probe_${detector} PROPERTIES
      LABELS linux_sanitizers ENVIRONMENT "${isoduo_sanitizer_environment}" TIMEOUT 30)
  endforeach()
endfunction()
