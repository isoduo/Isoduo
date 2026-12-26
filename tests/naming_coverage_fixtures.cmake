cmake_minimum_required(VERSION 3.25)

set(work "${BUILD_DIR}/naming_coverage_fixtures")
file(MAKE_DIRECTORY "${work}/source/src")
file(WRITE "${work}/source/src/example.cpp" [=[
#ifdef ISODUO_TEST_FONT_CATALOG
int bad_name() { return 0; }
#endif
]=])
file(COPY "${SOURCE_DIR}/.clang-tidy" DESTINATION "${work}/source")

function(check_configuration name flags header)
  set(directory "${work}/${name}")
  file(MAKE_DIRECTORY "${directory}/generated")
  file(WRITE "${directory}/generated/version.hpp" "${header}")
  file(WRITE "${directory}/compile_commands.json"
    "[{\"directory\":\"${directory}\",\"file\":\"${work}/source/src/example.cpp\",\"command\":\"clang++ -std=c++20 ${flags} -c ${work}/source/src/example.cpp\"}]")
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${work}/source" "-DBUILD_DIR=${directory}"
    "-DCLANG_TIDY=${CLANG_TIDY}" "-DCLANG_QUERY=${CLANG_QUERY}"
    "-DOUTPUT_FILE=${directory}/coverage.txt"
    -P "${SOURCE_DIR}/cmake/NamingCoverage.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(NOT result EQUAL 0 OR NOT EXISTS "${directory}/coverage.txt")
    message(FATAL_ERROR "Expected a coverage identity for ${name}. Exit ${result}\n${output}${errors}")
  endif()
  file(READ "${directory}/coverage.txt" coverage)
  set("${name}" "${coverage}" PARENT_SCOPE)
endfunction()

check_configuration(release "" "version 1")
check_configuration(equivalent "" "version 1")
check_configuration(fontCatalog "-DISODUO_TEST_FONT_CATALOG" "version 1")
check_configuration(generatedHeader "" "version 2")

if(NOT release STREQUAL equivalent OR release STREQUAL fontCatalog OR release STREQUAL generatedHeader)
  message(FATAL_ERROR "Equivalent inputs must share coverage while different defines and generated headers require distinct checks")
endif()

foreach(config IN ITEMS release fontCatalog)
  execute_process(COMMAND "${CLANG_TIDY}" "--config-file=${SOURCE_DIR}/.clang-tidy"
    "--checks=-*,readability-identifier-naming" "-p=${work}/${config}" "${work}/source/src/example.cpp"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(config STREQUAL "fontCatalog")
    if(NOT result EQUAL 1 OR NOT output MATCHES "invalid case style for [^\n]* 'bad_name'")
      message(FATAL_ERROR "Expected a naming diagnostic with the font catalog define\n${output}${errors}")
    endif()
  elseif(NOT result EQUAL 0 OR output MATCHES "bad_name")
    message(FATAL_ERROR "Expected clean analysis without the font catalog define\n${output}${errors}")
  endif()
endforeach()
