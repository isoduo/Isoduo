cmake_minimum_required(VERSION 3.25)

string(REGEX MATCH "^[0-9]+" major "${CLANG_VERSION}")
find_program(profdata NAMES "llvm-profdata-${major}" llvm-profdata REQUIRED)
find_program(readelf NAMES "llvm-readelf-${major}" llvm-readelf REQUIRED)

string(RANDOM LENGTH 24 ALPHABET 0123456789abcdef token)
set(report "${BUILD_DIR}/word-select-coverage/${token}")
file(MAKE_DIRECTORY "${report}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${report}/%m-%p.profraw"
  "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" --no-tests=error --output-on-failure
  -R "^word_select_icu_unavailable[.]unavailable_dictionary_selection_and_keyboard_use_per_character$"
  COMMAND_ERROR_IS_FATAL ANY)

file(GLOB profiles "${report}/*.profraw")
list(LENGTH profiles count)
if(NOT count EQUAL 1)
  message(FATAL_ERROR "Expected one executable profile, found ${count} in ${report}: ${profiles}")
endif()
execute_process(COMMAND "${readelf}" --notes "${TEST_EXE}"
  OUTPUT_VARIABLE notes COMMAND_ERROR_IS_FATAL ANY)
if(NOT notes MATCHES "Build ID: ([0-9a-f]+)")
  message(FATAL_ERROR "Missing build ID for ${TEST_EXE}")
endif()
set(expected_id "${CMAKE_MATCH_1}")
execute_process(COMMAND "${profdata}" show --binary-ids "${profiles}"
  OUTPUT_VARIABLE details ERROR_VARIABLE diagnostic OUTPUT_STRIP_TRAILING_WHITESPACE
  COMMAND_ERROR_IS_FATAL ANY)
if(diagnostic OR NOT details MATCHES "Binary IDs: *\n${expected_id}$")
  message(FATAL_ERROR "Expected executable build ID ${expected_id} in ${profiles}\n${details}\n${diagnostic}")
endif()
