cmake_minimum_required(VERSION 3.25)

# cmake -P this-script -- ccache cache-directory compiler [arguments...]
set(ENV{CCACHE_DIR} "${CMAKE_ARGV5}")
set(ENV{CCACHE_CONFIGPATH} /dev/null)
set(ENV{CCACHE_COMPILERCHECK} content)
# Reprocess includes even when a new file shadows a previously used header.
set(ENV{CCACHE_NODIRECT} 1)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(index RANGE 6 ${last})
  string(REPLACE ";" "\\;" argument "${CMAKE_ARGV${index}}")
  list(APPEND compile "${argument}")
endforeach()
execute_process(COMMAND "${CMAKE_ARGV4}" ${compile} RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(STATUS "Cached compilation failed, retrying without ccache")
  execute_process(COMMAND ${compile} COMMAND_ERROR_IS_FATAL ANY)
endif()
