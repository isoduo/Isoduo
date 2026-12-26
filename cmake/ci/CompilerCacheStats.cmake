cmake_minimum_required(VERSION 3.25)

# Read only this job's stats log. Restored lifetime counters and storage
# lookups (there can be several per compilation) are not build hit rates.
set(CACHE_HIT_RATE unavailable)
if(EXISTS "${COMPILER_STATS}")
  file(STRINGS "${COMPILER_STATS}" requests REGEX "^(direct_cache_hit|preprocessed_cache_hit|cache_miss)$")
  list(LENGTH requests total)
  if(total GREATER 0)
    list(FILTER requests EXCLUDE REGEX "^cache_miss$")
    list(LENGTH requests hits)
    math(EXPR percent "(100 * ${hits} + ${total} / 2) / ${total}")
    set(CACHE_HIT_RATE "${percent}% (${hits}/${total} cacheable C++ compilations)")
  endif()
endif()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  message(STATUS "Compiler cache hit rate: ${CACHE_HIT_RATE}")
  if(DEFINED ENV{GITHUB_OUTPUT})
    file(APPEND "$ENV{GITHUB_OUTPUT}" "CACHE_HIT_RATE=${CACHE_HIT_RATE}\n")
  endif()
endif()
