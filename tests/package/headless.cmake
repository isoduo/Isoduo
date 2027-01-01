# Exercise the opted-in package independently of Isoduo's own test build.
set(headless_build "${BUILD_DIR}/package-headless")
set(headless_prefix "${work}/headless-prefix")
load_cache("${BUILD_DIR}" READ_WITH_PREFIX producer_ CMAKE_C_COMPILER)
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${headless_build}"
  ${options} "-DCMAKE_C_COMPILER=${producer_CMAKE_C_COMPILER}" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}"
  -DISODUO_BUILD_DESKTOP=OFF -DISODUO_BUILD_TESTS=OFF -DISODUO_BUILD_TESTING=ON -DISODUO_INSTALL=ON
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${headless_build}" --config "${BUILD_TYPE}" --parallel 2
  --target isoduo_core isoduo_appearance_web isoduo_appearance_material isoduo_testing
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${headless_build}" "-DSOURCE_DIR=${SOURCE_DIR}"
  "-DCONFIG=${BUILD_TYPE}" -DDESKTOP=OFF -DTESTING=ON
  "-DSTATIC_PREFIX=${STATIC_PREFIX}" "-DSTATIC_SUFFIX=${STATIC_SUFFIX}"
  -P "${CMAKE_CURRENT_LIST_DIR}/install.cmake" COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${headless_build}/package-prefix" "${headless_prefix}")
set(headless_consumer "${work}/headless-consumer")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}/tests/package/headless_consumer" -B "${headless_consumer}"
  ${options} "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}" "-DIsoduo_DIR=${headless_prefix}/lib/cmake/Isoduo"
  "-DEXAMPLE=${SOURCE_DIR}/examples/headless_testing"
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${headless_consumer}" --config "${BUILD_TYPE}" --parallel 2
  COMMAND_ERROR_IS_FATAL ANY)
# The package step's report lists these scenarios by name.
file(MAKE_DIRECTORY "${work}/nested-results")
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${headless_consumer}" -C "${BUILD_TYPE}"
  --output-junit "${work}/nested-results/headless-consumer.xml"
  --output-on-failure --no-tests=error COMMAND_ERROR_IS_FATAL ANY)

# Repeat with the adapter and a consumer-owned GoogleTest dependency. The
# runner-independent build above is configured without any GoogleTest sources.
set(test_framework "${work}/assertion-framework")
file(MAKE_DIRECTORY "${test_framework}")
file(ARCHIVE_EXTRACT INPUT "${SOURCE_DIR}/third_party/googletest.tar.gz"
  DESTINATION "${test_framework}")
file(GLOB framework_sources LIST_DIRECTORIES true "${test_framework}/googletest-*")
list(LENGTH framework_sources framework_count)
if(NOT framework_count EQUAL 1)
  message(FATAL_ERROR "Expected one GoogleTest source directory")
endif()
set(assertion_consumer "${work}/assertion-consumer")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}/tests/package/headless_consumer" -B "${assertion_consumer}"
  ${options} "-DCMAKE_C_COMPILER=${producer_CMAKE_C_COMPILER}" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}"
  "-DIsoduo_DIR=${headless_prefix}/lib/cmake/Isoduo"
  "-DEXAMPLE=${SOURCE_DIR}/examples/headless_testing" "-DGTEST_SOURCE=${framework_sources}"
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${assertion_consumer}" --config "${BUILD_TYPE}"
  --target headless_assertions COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${assertion_consumer}" -C "${BUILD_TYPE}"
  -R "^headless_assertions$" --output-junit "${work}/nested-results/assertion-consumer.xml"
  --output-on-failure --no-tests=error COMMAND_ERROR_IS_FATAL ANY)
