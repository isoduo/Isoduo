cmake_minimum_required(VERSION 3.25)

file(TO_CMAKE_PATH "${BUILD_DIR}" BUILD_DIR)
file(TO_CMAKE_PATH "${SOURCE_DIR}" SOURCE_DIR)

# Identical database entries retain the compiler, options and defines, including
# the definition on the desktop public API failure test. Only relocate the build tree.
file(READ "${BUILD_DIR}/compile_commands.json" database)
string(REPLACE "${BUILD_DIR}/" "<build>/" database "${database}")
string(REPLACE "\"${BUILD_DIR}\"" "\"<build>\"" database "${database}")
# Ninja on Windows uses native paths in the JSON-escaped command field.
if(CMAKE_HOST_WIN32)
  string(REPLACE "/" [=[\\]=] windowsBuildDir "${BUILD_DIR}")
  string(REPLACE "${windowsBuildDir}\\\\" "<build>/" database "${database}")
endif()
string(SHA256 databaseHash "${database}")
set(inputs "database=${databaseHash}\ncmake=${CMAKE_VERSION}\n")

file(GLOB_RECURSE generated RELATIVE "${BUILD_DIR}" LIST_DIRECTORIES FALSE
  "${BUILD_DIR}/generated/*"
  "${BUILD_DIR}/freetype/include/*"
  "${BUILD_DIR}/harfbuzz/include/*")
list(SORT generated)
foreach(path IN LISTS generated)
  file(SHA256 "${BUILD_DIR}/${path}" digest)
  string(APPEND inputs "${path}=${digest}\n")
endforeach()

if(EXISTS "${BUILD_DIR}/CMakeCache.txt")
  load_cache("${BUILD_DIR}" READ_WITH_PREFIX cache_
    ISODUO_CLANG_TIDY ISODUO_CLANG_QUERY CMAKE_C_COMPILER CMAKE_CXX_COMPILER)
  set(CLANG_TIDY "${cache_ISODUO_CLANG_TIDY}")
  set(CLANG_QUERY "${cache_ISODUO_CLANG_QUERY}")
  set(compilers CMAKE_C_COMPILER CMAKE_CXX_COMPILER)
endif()
foreach(tool IN ITEMS CLANG_TIDY CLANG_QUERY ${compilers})
  if(tool IN_LIST compilers)
    set(executable "${cache_${tool}}")
  else()
    set(executable "${${tool}}")
  endif()
  if(NOT IS_ABSOLUTE "${executable}")
    find_program(resolvedTool NAMES "${executable}" NO_CACHE REQUIRED)
    set(executable "${resolvedTool}")
    unset(resolvedTool)
  endif()
  file(SHA256 "${executable}" digest)
  string(APPEND inputs "${tool}=${digest}\n")
endforeach()

file(SHA256 "${SOURCE_DIR}/.clang-tidy" rules)
string(APPEND inputs "rules=${rules}\n")

if(HOSTED)
  # The hosted image and developer environment supply compiler system headers.
  # A missing identity or source mismatch prevents sharing.
  foreach(name IN ITEMS GITHUB_SHA GITHUB_EVENT_NAME GITHUB_REF ImageOS ImageVersion
      VCToolsVersion WindowsSDKVersion INCLUDE)
    if("$ENV{${name}}" STREQUAL "")
      message(FATAL_ERROR "Missing hosted naming input ${name}")
    endif()
    string(APPEND inputs "${name}=$ENV{${name}}\n")
  endforeach()
  foreach(name IN ITEMS CL _CL_ CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH PATH)
    string(APPEND inputs "${name}=$ENV{${name}}\n")
  endforeach()
  find_program(git git REQUIRED)
  execute_process(COMMAND "${git}" rev-parse HEAD WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND "${git}" status --porcelain=v1 --untracked-files=all --ignore-submodules=none
    WORKING_DIRECTORY "${SOURCE_DIR}" OUTPUT_VARIABLE changes COMMAND_ERROR_IS_FATAL ANY)
  if(NOT revision STREQUAL "$ENV{GITHUB_SHA}" OR changes)
    message(FATAL_ERROR "Naming coverage requires a clean checkout at the workflow revision")
  endif()
endif()

string(SHA256 identity "${inputs}")
file(WRITE "${OUTPUT_FILE}" "${identity}\n")
message(STATUS "Windows clang-cl Release desktop naming input identity: ${identity}")
if(PUBLISH AND DEFINED ENV{GITHUB_OUTPUT})
  file(APPEND "$ENV{GITHUB_OUTPUT}" "artifact=windows-release-naming-${identity}\n")
endif()
