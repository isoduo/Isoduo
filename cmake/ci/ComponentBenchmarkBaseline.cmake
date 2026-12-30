# Carry component benchmark reports between CI runs. A main run stores its screen
# reports; later runs with the same key restore and compare against them.
# -DMODE=key|store|report -DBUILD_DIR=<build> [-DCONFIG=<config>] [-DBASELINE_DIR=<dir>]
cmake_minimum_required(VERSION 3.25)
if(MODE STREQUAL "key")
  # Compiler, configuration, build flags and machine class, written at build generation.
  file(SHA256 "${BUILD_DIR}/component-benchmark-key-${CONFIG}.txt" key)
  file(APPEND "$ENV{GITHUB_OUTPUT}" "key=${key}\n")
elseif(MODE STREQUAL "store")
  foreach(mode IN ITEMS PLAIN COUNTED)
    set(name "component-benchmark-${mode}-screen.json")
    file(MAKE_DIRECTORY "${BASELINE_DIR}")
    file(COPY_FILE "${BUILD_DIR}/${name}" "${BASELINE_DIR}/${name}")
  endforeach()
elseif(MODE STREQUAL "report")
  set(comparison "${BUILD_DIR}/component-benchmark-comparison.txt")
  set(table "no comparable baseline: the benchmark report was not produced.\n")
  if(EXISTS "${comparison}")
    file(READ "${comparison}" table)
  endif()
  file(APPEND "$ENV{GITHUB_STEP_SUMMARY}"
    "### Component benchmarks (elapsed time is advisory)\n\n```text\n${table}```\n")
else()
  message(FATAL_ERROR "Unknown benchmark baseline mode: ${MODE}")
endif()
