# Allocation count ceilings per measured iteration. Repetitions of one binary
# agree exactly, so only a fixed expectation can show that the work grew. Each
# ceiling lies above the MSVC, clang-cl, Clang and GCC counts and below twice the
# smallest of them. Standard libraries grow containers differently, so these are
# ceilings instead of exact counts. Requested bytes follow library object sizes
# and have no common limit.
function(component_benchmark_allocation_problem phase size calls result)
  if(phase STREQUAL "create")
    math(EXPR limit "5 * ${size} / 2 + 50")  # two per component
  elseif(phase STREQUAL "remove")
    set(limit 1)
  elseif(phase MATCHES "^(propagate|hit|miss)$")
    set(limit 0)
  elseif(phase STREQUAL "repeatedUpdates")
    set(limit 128)  # three for each of 32 updates, at every tree size
  elseif(phase MATCHES "^(resizeLayout|scrollLayout)$")
    math(EXPR limit "55 * ${size} + 300")  # about 45 per component
  elseif(phase STREQUAL "drawList")
    set(limit 110)  # container growth only, so it barely follows the tree size
  else()
    set(${result} "no allocation limit for ${phase}" PARENT_SCOPE)
    return()
  endif()
  set(problem "")
  if(calls GREATER limit)
    set(problem "${phase}/${size}: ${calls} allocations exceed the limit of ${limit}")
  endif()
  set(${result} "${problem}" PARENT_SCOPE)
endfunction()
