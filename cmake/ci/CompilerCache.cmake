if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|GNU)$"
    AND NOT CMAKE_CXX_COMPILER_LAUNCHER AND NOT "$ENV{ISODUO_COMPILER_CACHE}" STREQUAL "")
  find_program(isoduo_ccache ccache NO_CACHE)
  if(NOT isoduo_ccache)
    message(STATUS "ccache unavailable, compiling normally")
  endif()
endif()

# Only opt in framework targets. A directory-wide launcher would also
# include third-party builds in the compiler hit rate.
function(isoduo_use_compiler_cache target)
  if(NOT isoduo_ccache)
    return()
  endif()
  set(platform "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
  set(toolchain "${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
  set(scope core)
  if(ISODUO_BUILD_DESKTOP)
    set(scope desktop)
  endif()
  set(cache_dir "$ENV{ISODUO_COMPILER_CACHE}/${platform}/${toolchain}/${CMAKE_BUILD_TYPE}-${scope}")
  set_property(TARGET ${target} PROPERTY CXX_COMPILER_LAUNCHER "${CMAKE_COMMAND}" -P
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CompileWithCache.cmake" -- "${isoduo_ccache}" "${cache_dir}")
endfunction()
