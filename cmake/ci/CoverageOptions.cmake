option(ISODUO_LLVM_COVERAGE "Instrument a Linux Clang core test build" OFF)
if(ISODUO_LLVM_COVERAGE)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
      OR ISODUO_BUILD_DESKTOP OR NOT ISODUO_BUILD_TESTS OR ISODUO_INSTALL)
    message(FATAL_ERROR "LLVM coverage requires a Linux Clang core test build with installation disabled")
  endif()
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fprofile-instr-generate>
    $<$<COMPILE_LANGUAGE:CXX>:-fcoverage-mapping>)
  add_link_options(-fprofile-instr-generate -Wl,--build-id)
endif()
