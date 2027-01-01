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
# The reporter reads changed sources to tell comments from code that was compiled out.
string(REPEAT "statement();\n" 10 statements)
file(WRITE "${FIXTURE_DIR}/src/new.cpp" "${statements}")
file(WRITE "${FIXTURE_DIR}/src/added.cpp" "newFunction();\n")
file(WRITE "${FIXTURE_DIR}/coverage.info" "SF:${FIXTURE_DIR}/src/new.cpp\nDA:2,1\nDA:3,0\nend_of_record\nSF:${FIXTURE_DIR}/src/added.cpp\nDA:1,5\nend_of_record\n")
function(expect stage expected exit_expected)
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${FIXTURE_DIR}" "-DPATCH=${FIXTURE_DIR}/diff"
    "-DLCOV=${FIXTURE_DIR}/coverage.info" "-DSTAGE=${stage}"
    -P "${REPORTER}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(NOT result EQUAL exit_expected OR NOT "${output}${error}" MATCHES "${expected}")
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

# Lines without an LLVM record in a measured file. Only the active branch and the
# function around it have records, as in a Linux export of platform code.
file(WRITE "${FIXTURE_DIR}/src/platform.cpp" [=[
// Heading with "a quote" and ; [brackets
int declared();
/* A block comment that
   spans lines */
int value(int v) {
#ifdef _WIN32
    // Windows only
    v += 1;
#else
    v += 2;
#endif
#if defined(EXTRA) && \
    defined(MORE)
    v += 3;
#endif
    return v;
}
#ifdef _WIN32
int windowsOnly() { return 1; }
#endif
]=])
file(WRITE "${FIXTURE_DIR}/coverage.info"
  "SF:${FIXTURE_DIR}/src/platform.cpp\nDA:5,1\nDA:10,1\nDA:16,1\nDA:17,1\nend_of_record\n")
function(changed line)
  file(WRITE "${FIXTURE_DIR}/diff" "+++ b/src/platform.cpp\n@@ -0,0 +${line} @@\n")
endfunction()
foreach(line 1 2 3 4 6 7 9 11 12 13 15 18 20)
  changed(${line})
  expect(enforce "not_applicable" 0)
endforeach()
foreach(line 8 14 19)
  changed(${line})
  expect(enforce "unavailable" 1)
  expect(advisory "unavailable" 0)
endforeach()
changed(10)
expect(enforce "passed [(]1/1[)]" 0)
file(REMOVE "${FIXTURE_DIR}/src/platform.cpp")
changed(2)
expect(enforce "unavailable" 1)

# A diff without the a/ and b/ prefixes must not look like an empty change.
file(WRITE "${FIXTURE_DIR}/diff"
  "diff --git src/new.cpp src/new.cpp\n--- src/new.cpp\n+++ src/new.cpp\n@@ -0,0 +1 @@\n")
expect(baseline "unrecognized diff format" 1)
file(WRITE "${FIXTURE_DIR}/diff" "Binary files differ\n")
expect(baseline "unrecognized diff format" 1)

# The source excerpt after a hunk range can hold an unbalanced bracket.
file(WRITE "${FIXTURE_DIR}/src/new.cpp" "covered();\nuncovered();\n")
file(WRITE "${FIXTURE_DIR}/coverage.info"
  "SF:${FIXTURE_DIR}/src/new.cpp\nDA:1,1\nDA:2,0\nend_of_record\n")
file(WRITE "${FIXTURE_DIR}/diff"
  "+++ b/src/new.cpp\n@@ -0,0 +1 @@ int table[\n@@ -0,0 +2 @@\n")
expect(enforce "below_threshold [(]1/2" 1)
