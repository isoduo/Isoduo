cmake_minimum_required(VERSION 3.25)
set(input "${CMAKE_CURRENT_BINARY_DIR}/ci-feedback-fixture")
file(MAKE_DIRECTORY "${input}")
set(sha 0123456789012345678901234567890123456789)
file(WRITE "${input}/runs.json" "{
  \"workflow_runs\": [{
    \"id\": 1, \"run_attempt\": 1, \"name\": \"Linux\", \"event\": \"push\",
    \"head_sha\": \"${sha}\", \"status\": \"completed\", \"conclusion\": \"success\"
  }]
}")
file(WRITE "${input}/1-1.json" "{
  \"total_count\": 2,
  \"jobs\": [{
    \"id\": 11, \"run_id\": 1, \"run_attempt\": 1, \"head_sha\": \"${sha}\",
    \"name\": \"Linux clang\", \"status\": \"completed\", \"conclusion\": \"success\",
    \"created_at\": \"2027-01-01T00:00:00Z\",
    \"started_at\": \"2027-01-01T00:00:10Z\", \"completed_at\": \"2027-01-01T00:04:10Z\",
    \"steps\": [{
      \"name\": \"Run primary core tests\", \"status\": \"completed\", \"conclusion\": \"success\",
      \"completed_at\": \"2027-01-01T00:03:00Z\"
    }, {
      \"name\": \"Build Clang core\", \"status\": \"completed\", \"conclusion\": \"success\",
      \"started_at\": \"2027-01-01T00:00:20Z\", \"completed_at\": \"2027-01-01T00:02:30Z\"
    }]
  }, {
    \"id\": 12, \"run_id\": 1, \"run_attempt\": 1, \"head_sha\": \"${sha}\",
    \"name\": \"Linux gcc\", \"status\": \"completed\", \"conclusion\": \"success\",
    \"created_at\": \"2027-01-01T00:00:00Z\",
    \"started_at\": \"2027-01-01T00:00:20Z\", \"completed_at\": \"2027-01-01T00:05:20Z\",
    \"steps\": [{
      \"name\": \"Build desktop\", \"status\": \"completed\", \"conclusion\": \"success\",
      \"started_at\": \"2027-01-01T00:03:20Z\", \"completed_at\": \"2027-01-01T00:05:15Z\"
    }]
  }]
}")

function(assert_report)
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DRUNS_FILE=${input}/runs.json" "-DJOBS_DIR=${input}" "-DREVISION=${sha}"
    -DEVENT=push -DTRIGGERED_AT=2026-12-31T23:59:50Z -DREQUIRED_WORKFLOWS=Linux
    ${extra_args} -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/ReportFeedback.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE report ERROR_VARIABLE errors)
  foreach(expected IN LISTS ARGN)
    string(FIND "${report}" "${expected}" position)
    if(NOT result EQUAL 0 OR position LESS 0)
      message(FATAL_ERROR "Expected report to contain '${expected}'. Exit ${result}\n${report}\n${errors}")
    endif()
  endforeach()
endfunction()

assert_report(
  "First complete core result: 190 s (success, within 300 s)"
  "Final required result: 330 s (success)"
  "Linux clang: success, duration 240 s, queue 10 s"
  "Linux gcc: success, duration 300 s, queue 20 s"
  "Build Clang core: 130 s"
  "Build desktop: 115 s"
  "Total runner usage: 540 s (9.00 min)"
  "Cache hit rate: unavailable"
  "Confirmed selection misses: unavailable")

file(READ "${input}/runs.json" runs)
file(READ "${input}/1-1.json" jobs)

# Push runs have separate Core, Render and Linux jobs. Only Core sets run-name.
string(JSON push SET "${runs}" workflow_runs 0 path [[".github/workflows/linux.yml"]])
foreach(id IN ITEMS 2 3)
  string(JSON run GET "${runs}" workflow_runs 0)
  string(JSON run SET "${run}" id "${id}")
  if(id EQUAL 2)
    string(JSON run SET "${run}" path [[".github/workflows/core.yml"]])
    string(JSON run SET "${run}" name [["Push / refs/heads/main"]])
    string(JSON run SET "${run}" display_title [["Push / refs/heads/main"]])
    set(job "Core / Windows clang-cl Release")
  else()
    string(JSON run SET "${run}" path [[".github/workflows/render.yml"]])
    string(JSON run SET "${run}" name [["Render"]])
    set(job "Windows native and rendering / Release")
  endif()
  math(EXPR index "${id} - 1")
  string(JSON push SET "${push}" workflow_runs ${index} "${run}")
  file(WRITE "${input}/${id}-1.json" "{\"total_count\":1,\"jobs\":[{"
    "\"id\":${id}1,\"run_id\":${id},\"run_attempt\":1,\"head_sha\":\"${sha}\","
    "\"name\":\"${job}\",\"status\":\"completed\",\"conclusion\":\"success\","
    "\"started_at\":\"2027-01-01T00:00:10Z\",\"completed_at\":\"2027-01-01T00:06:10Z\"}]}")
endforeach()
file(WRITE "${input}/runs.json" "${push}")
set(extra_args -UREQUIRED_WORKFLOWS)
assert_report("Core run 2 attempt 1: success" "First complete core result: 190 s"
  "Final required result: 380 s (success)" "Total runner usage: 1260 s")
string(JSON other SET "${push}" workflow_runs 1 path [[".github/workflows/uia.yml"]])
string(JSON other SET "${other}" workflow_runs 1 name [["Core"]])
file(WRITE "${input}/runs.json" "${other}")
assert_report("Required workflow Core: unavailable" "Final required result: unavailable (incomplete)")

string(JSON caller SET "${runs}" workflow_runs 0 name "\"Core\"")
string(JSON caller SET "${caller}" workflow_runs 0 event "\"pull_request\"")
string(JSON called SET "${jobs}" jobs 0 name "\"Linux / Linux clang\"")
string(JSON called SET "${called}" jobs 1 name "\"Linux / Linux desktop gcc\"")
string(JSON called SET "${called}" total_count 3)
string(JSON called SET "${called}" jobs 2
  "{\"id\":13,\"run_id\":1,\"run_attempt\":1,\"head_sha\":\"${sha}\",\"name\":\"Release archives\",\"status\":\"completed\",\"conclusion\":\"skipped\"}")
file(WRITE "${input}/runs.json" "${caller}")
file(WRITE "${input}/1-1.json" "${called}")
set(extra_args -DEVENT=pull_request -DREQUIRED_WORKFLOWS=Core -DPLANNED_SKIPS=Release\ archives)
assert_report("First complete core result: 190 s" "Build desktop: 115 s"
  "Total runner usage: 540 s" "Final required result: 330 s (success)")
# The advisory job finishes after the last required job and consumes 22 seconds.
string(JSON called SET "${called}" total_count 4)
string(JSON called SET "${called}" jobs 3 "{
  \"id\":14,\"run_id\":1,\"run_attempt\":1,\"head_sha\":\"${sha}\",\"name\":\"Selection comparison\",
  \"status\":\"completed\",\"conclusion\":\"failure\",\"created_at\":\"2027-01-01T00:05:20Z\",
  \"started_at\":\"2027-01-01T00:05:25Z\",\"completed_at\":\"2027-01-01T00:05:47Z\"}")
file(WRITE "${input}/1-1.json" "${called}")
assert_report("Selection comparison: failure, duration 22 s, queue 5 s"
  "Total runner usage: 562 s (9.37 min)" "Final required result: 330 s (success)")
set(extra_args -DEVENT=pull_request -DREQUIRED_WORKFLOWS=Core)
assert_report("Final required result: unavailable (incomplete)")
file(WRITE "${input}/runs.json" "${runs}")
file(WRITE "${input}/1-1.json" "${jobs}")
file(WRITE "${input}/compiler.stats"
  "# a.cpp\nlocal_storage_hit\npreprocessed_cache_hit\n# b.cpp\ncache_miss\n# c.cpp\ncache_miss\n")
set(extra_args "-DCOMPILER_STATS=${input}/compiler.stats")
assert_report("Cache hit rate: 33% (1/3 cacheable C++ compilations)")
set(ENV{GITHUB_OUTPUT} "${input}/outputs")
set(ENV{GITHUB_STEP_SUMMARY} "${input}/summary")
file(WRITE "${input}/outputs" "")
file(WRITE "${input}/summary" "")
execute_process(COMMAND "${CMAKE_COMMAND}" ${extra_args}
  -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/CompilerCacheStats.cmake" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${input}/outputs" outputs)
file(READ "${input}/summary" summary)
if(NOT outputs MATCHES "CACHE_HIT_RATE=33%" OR NOT summary MATCHES "Compiler cache hit rate: 33%")
  message(FATAL_ERROR "Missing compiler hit rate in Actions outputs '${outputs}' or summary '${summary}'")
endif()
file(WRITE "${input}/compiler.stats" "cache_miss\n")
assert_report("Cache hit rate: 0% (0/1 cacheable C++ compilations)")
file(WRITE "${input}/compiler.stats" "unsupported_compiler_option\n")
assert_report("Cache hit rate: unavailable")
set(extra_args "")
string(REPLACE "\"run_attempt\": 1" "\"run_attempt\": 2" retried_runs "${runs}")
string(REPLACE "\"run_attempt\": 1" "\"run_attempt\": 2" retried_jobs "${jobs}")
string(REPLACE "\"total_count\": 2" "\"total_count\": 3" partial_jobs "${retried_jobs}")
file(WRITE "${input}/runs.json" "${retried_runs}")
file(WRITE "${input}/1-2.json" "${partial_jobs}")
assert_report(
  "Linux run 1 attempt 2: success (retried)"
  "Job inventory: incomplete"
  "Final required result: unavailable (incomplete)"
  "Total runner usage: unavailable (known usage 540 s)")

string(JSON cancelled SET "${runs}" workflow_runs 0 conclusion "\"cancelled\"")
string(JSON cancelled_run GET "${cancelled}" workflow_runs 0)
string(JSON cancelled_run SET "${cancelled_run}" id "2")
string(JSON cancelled_run SET "${cancelled_run}" head_sha "\"abcdef0123456789abcdef0123456789abcdef01\"")
string(JSON combined SET "${retried_runs}" workflow_runs 1 "${cancelled_run}")
file(WRITE "${input}/runs.json" "${combined}")
set(extra_args -DSUPERSEDED_RUN_IDS=2 -DCACHE_HIT_RATE=0% -DCONFIRMED_SELECTION_MISSES=0 -DFINAL_TARGET_SECONDS=300)
file(WRITE "${input}/1-2.json" "${retried_jobs}")
assert_report(
  "Linux run 2 attempt 1: superseded (cancelled)"
  "Final required result: 330 s (success, exceeds 300 s)"
  "Cache hit rate: 0%"
  "Confirmed selection misses: 0")

file(WRITE "${input}/runs.json" "${cancelled}")
set(extra_args "")
string(JSON jobs SET "${jobs}" jobs 0 steps 0 conclusion "\"cancelled\"")
file(WRITE "${input}/1-1.json" "${jobs}")
assert_report(
  "Linux run 1 attempt 1: cancelled"
  "First complete core result: unavailable"
  "Final required result: unavailable (incomplete)")

string(JSON legacy_jobs SET "${jobs}" jobs 0 steps 0 [=[
  {"name": "Build and test core", "status": "completed", "conclusion": "success",
   "completed_at": "2027-01-01T00:06:00Z"}
]=])
string(JSON legacy_jobs SET "${legacy_jobs}" jobs 0 completed_at "\"2027-01-01T00:07:00Z\"")
file(WRITE "${input}/runs.json" "${runs}")
file(WRITE "${input}/1-1.json" "${legacy_jobs}")
assert_report(
  "First complete core result: by 370 s (success, upper bound from combined step)"
  "Core milestone step: Build and test core")
