cmake_minimum_required(VERSION 3.25)
find_package(Git REQUIRED)
if(NOT IS_ABSOLUTE "${BUILD_DIR}" OR NOT EXISTS "${BUILD_DIR}/CMakeCache.txt")
  message(FATAL_ERROR "Run button_archive from the configured core build")
endif()
set(work "${BUILD_DIR}/button-archive")
set(src "${work}/src")
set(binary "${work}/build")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${src}")
execute_process(COMMAND "${GIT_EXECUTABLE}" archive --format=tar "--output=${work}/source.tar" HEAD
  WORKING_DIRECTORY "${SOURCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
file(ARCHIVE_EXTRACT INPUT "${work}/source.tar" DESTINATION "${src}")

set(configure "${CMAKE_COMMAND}" -S "${src}" -B "${binary}" -G Ninja
  "-DCMAKE_C_COMPILER=${CC}" "-DCMAKE_CXX_COMPILER=${COMPILER}" "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}"
  -DCMAKE_BUILD_TYPE=Release -DISODUO_BUILD_DESKTOP=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
set(archive "${src}/third_party/googletest.tar.gz")
file(RENAME "${archive}" "${work}/original.tar.gz")
file(COPY_FILE "${work}/original.tar.gz" "${archive}")
file(APPEND "${archive}" "modified")
execute_process(COMMAND ${configure} -DISODUO_BUILD_TESTS=ON RESULT_VARIABLE result
  OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(result EQUAL 0 OR NOT errors MATCHES "googletest.tar.gz source checksum mismatch")
  message(FATAL_ERROR "Expected a GoogleTest checksum rejection: ${output}${errors}")
endif()

# With the dependency absent, install and exercise the ordinary core package.
file(REMOVE "${archive}")
execute_process(COMMAND ${configure} -DISODUO_BUILD_TESTS=OFF COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${binary}" --target
  isoduo_core isoduo_appearance_web isoduo_appearance_material COMMAND_ERROR_IS_FATAL ANY)
set(package "-DBUILD_DIR=${binary}" "-DSOURCE_DIR=${src}" -DDESKTOP=OFF)
execute_process(COMMAND "${CMAKE_COMMAND}" ${package} -DCONFIG=Release
  "-DSTATIC_PREFIX=${STATIC_PREFIX}" "-DSTATIC_SUFFIX=${STATIC_SUFFIX}"
  -P "${src}/tests/package/install.cmake" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" ${package} -DBUILD_TYPE=Release -DGENERATOR=Ninja
  "-DCOMPILER=${COMPILER}" "-DMAKE_PROGRAM=${MAKE_PROGRAM}" "-DTOOLSET=${TOOLSET}"
  -P "${src}/tests/package/consumer.cmake" COMMAND_ERROR_IS_FATAL ANY)

file(RENAME "${work}/original.tar.gz" "${archive}")
execute_process(COMMAND ${configure} -DISODUO_BUILD_TESTS=ON COMMAND_ERROR_IS_FATAL ANY)
include("${CMAKE_CURRENT_LIST_DIR}/button_verdict.cmake")
