cmake_minimum_required(VERSION 3.25)
file(MAKE_DIRECTORY "${FIXTURE_DIR}")
file(WRITE "${FIXTURE_DIR}/diff" [=[
diff --git a/src/old.cpp b/src/new.cpp
similarity index 70%
rename from src/old.cpp
rename to src/new.cpp
--- a/src/old.cpp
+++ b/src/new.cpp
@@ -2,1 +2,3 @@
-old
+covered()
+uncovered()
+// comment
diff --git a/src/deleted.cpp b/src/deleted.cpp
deleted file mode 100644
--- a/src/deleted.cpp
+++ /dev/null
@@ -1,1 +0,0 @@
-removed()
diff --git a/src/added.cpp b/src/added.cpp
new file mode 100644
--- /dev/null
+++ b/src/added.cpp
@@ -0,0 +1 @@
+newFunction()
]=])
file(WRITE "${FIXTURE_DIR}/coverage.info" "SF:${FIXTURE_DIR}/src/new.cpp\nDA:2,1\nDA:3,0\nend_of_record\nSF:${FIXTURE_DIR}/src/added.cpp\nDA:1,5\nend_of_record\n")
function(expect stage expected exit_expected)
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${FIXTURE_DIR}" "-DPATCH=${FIXTURE_DIR}/diff"
    "-DLCOV=${FIXTURE_DIR}/coverage.info" "-DSTAGE=${stage}"
    -P "${REPORTER}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(NOT result EQUAL exit_expected OR NOT output MATCHES "${expected}")
    message(FATAL_ERROR "Expected ${expected} with exit ${exit_expected}, got ${result}\n${output}\n${error}")
  endif()
endfunction()
expect(baseline "2/3" 0)
expect(advisory "below_threshold" 0)
expect(enforce "below_threshold" 1)
file(WRITE "${FIXTURE_DIR}/diff" "+++ b/src/new.cpp\n@@ -3,0 +4 @@\n+// comment\n")
expect(enforce "not_applicable" 0)
file(WRITE "${FIXTURE_DIR}/diff" "+++ b/src/unmeasured.cpp\n@@ -0,0 +1 @@\n+unmeasured()\n")
expect(enforce "unavailable" 1)
expect(advisory "unavailable" 0)

file(WRITE "${FIXTURE_DIR}/diff" "+++ b/src/new.cpp\n@@ -1,0 +1,10 @@\n")
file(WRITE "${FIXTURE_DIR}/coverage.info" "SF:${FIXTURE_DIR}/src/new.cpp\n")
foreach(line RANGE 1 8)
  file(APPEND "${FIXTURE_DIR}/coverage.info" "DA:${line},1\n")
endforeach()
file(APPEND "${FIXTURE_DIR}/coverage.info" "DA:9,0\nDA:10,0\nend_of_record\n")
expect(enforce "below_threshold [(]8/10" 1)
file(APPEND "${FIXTURE_DIR}/coverage.info" "SF:${FIXTURE_DIR}/src/new.cpp\nDA:9,1\nend_of_record\n")
expect(enforce "passed [(]9/10" 0)
expect(advisory "passed [(]9/10" 0)
file(APPEND "${FIXTURE_DIR}/coverage.info" "SF:${FIXTURE_DIR}/src/new.cpp\nDA:10,1\nend_of_record\n")
expect(enforce "passed [(]10/10" 0)
file(REMOVE "${FIXTURE_DIR}/coverage.info")
expect(baseline "unavailable" 1)
