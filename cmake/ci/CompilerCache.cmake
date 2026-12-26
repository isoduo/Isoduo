if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|GNU)$"
    OR CMAKE_CXX_COMPILER_LAUNCHER OR "$ENV{ISODUO_COMPILER_CACHE}" STREQUAL "")
  return()
endif()

find_program(isoduo_ccache ccache NO_CACHE)
if(isoduo_ccache)
  set(platform "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
  set(toolchain "${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
  set(scope core)
  if(ISODUO_BUILD_DESKTOP)
    set(scope desktop)
  endif()
  set(cache_dir "$ENV{ISODUO_COMPILER_CACHE}/${platform}/${toolchain}/${CMAKE_BUILD_TYPE}-${scope}")
  set(CMAKE_CXX_COMPILER_LAUNCHER "${isoduo_ccache}"
    "cache_dir=${cache_dir}" compiler_check=content direct_mode=false)
else()
  message(STATUS "ccache unavailable, compiling normally")
endif()
