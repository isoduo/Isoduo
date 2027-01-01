set(commit eddb0241389718a23a42db6af5f0164b6e0139af)
set(archive "${PROJECT_SOURCE_DIR}/third_party/benchmark.tar.gz")
include("${CMAKE_CURRENT_LIST_DIR}/component_benchmark_digest.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${archive}")
verify_component_benchmark_digest("${archive}")

set(sources "${PROJECT_BINARY_DIR}/sources")
file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${sources}")
set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
set(BENCHMARK_DOWNLOAD_DEPENDENCIES OFF)
set(BENCHMARK_ENABLE_LIBPFM OFF)
set(BENCHMARK_ENABLE_WERROR OFF)
set(BENCHMARK_ENABLE_ASSEMBLY_TESTS OFF)
set(BUILD_SHARED_LIBS OFF)
# Google Benchmark takes library_version from git describe in its source directory. The extracted archive has no
# repository of its own, so keep git from finding the one around the build tree.
set(git_environment GIT_DIR GIT_CEILING_DIRECTORIES)
foreach(name IN LISTS git_environment)
  if(DEFINED ENV{${name}})
    set(saved_${name} "$ENV{${name}}")
  endif()
endforeach()
unset(ENV{GIT_DIR})
set(ENV{GIT_CEILING_DIRECTORIES} "${sources}")
add_subdirectory("${sources}/benchmark-${commit}" "${PROJECT_BINARY_DIR}/google-benchmark" EXCLUDE_FROM_ALL)
foreach(name IN LISTS git_environment)
  if(DEFINED saved_${name})
    set(ENV{${name}} "${saved_${name}}")
  else()
    unset(ENV{${name}})
  endif()
endforeach()
if(MSVC)
  target_compile_definitions(benchmark PRIVATE "$<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0>")
endif()

cmake_host_system_information(RESULT cpu_model QUERY PROCESSOR_NAME)
if(ISODUO_BENCHMARK_MACHINE_CLASS)
  set(machine_class "${ISODUO_BENCHMARK_MACHINE_CLASS}")
else()
  cmake_host_system_information(RESULT machine_class QUERY HOSTNAME)
endif()
string(SHA256 machine_signature "${machine_class}|${cpu_model}")

# Record build inputs that can affect timing comparability.
foreach(config Debug Release RelWithDebInfo MinSizeRel)
  string(TOUPPER "${config}" upper)
  string(SHA256 signature
    "screen-v2|${CMAKE_SYSTEM_NAME}|${CMAKE_SYSTEM_PROCESSOR}|${CMAKE_SIZEOF_VOID_P}|${CMAKE_CXX_COMPILER_TARGET}|${CMAKE_CXX_COMPILER_FRONTEND_VARIANT}|${CMAKE_CXX_FLAGS}|${CMAKE_CXX_FLAGS_${upper}}|${CMAKE_INTERPROCEDURAL_OPTIMIZATION}|${CMAKE_INTERPROCEDURAL_OPTIMIZATION_${upper}}|${CMAKE_MSVC_RUNTIME_LIBRARY}")
  string(APPEND signatures "$<$<CONFIG:${config}>:${signature}>")
endforeach()
# CI restores a saved baseline only under an identical key. The revision is bound
# inside each report, which names the source of the baseline in the comparison.
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
include("${CMAKE_CURRENT_LIST_DIR}/component_benchmark_caches.cmake")
benchmark_cache_topology("/sys/devices/system/cpu/cpu0/cache" caches)
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/component-benchmark-key-$<CONFIG>.txt" CONTENT
  "benchmark-${commit}|${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}|$<CONFIG>|${signatures}|${machine_signature}|${cores}|${caches}\n")

foreach(target isoduo_component_benchmark isoduo_component_benchmark_allocations)
  add_executable(${target} "${PROJECT_SOURCE_DIR}/tests/component_workloads.cpp")
  isoduo_target(${target})
  target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_link_libraries(${target} PRIVATE Isoduo::Core isoduo_render isoduo_appearance_web benchmark::benchmark)
  target_compile_definitions(${target} PRIVATE
    ISODUO_COMPONENT_BENCHMARK
    ISODUO_WORKLOAD_FONT="${PROJECT_SOURCE_DIR}/tests/package/headless_consumer/reference/RobotoMono-Regular.ttf"
    ISODUO_WORKLOAD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
    ISODUO_WORKLOAD_MACHINE_SIGNATURE="${machine_signature}"
    ISODUO_WORKLOAD_BUILD_SIGNATURE="${signatures}"
    ISODUO_WORKLOAD_CONFIG="$<CONFIG>"
    ISODUO_WORKLOAD_REVISION="${revision}"
    ISODUO_WORKLOAD_DIRTY="${dirty}")
endforeach()
target_compile_definitions(isoduo_component_benchmark PRIVATE ISODUO_WORKLOAD_NO_ALLOCATIONS)
