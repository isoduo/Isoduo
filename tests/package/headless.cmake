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
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${headless_consumer}" -C "${BUILD_TYPE}"
  --output-on-failure --no-tests=error COMMAND_ERROR_IS_FATAL ANY)
