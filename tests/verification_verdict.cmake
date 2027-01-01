cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/package_exception.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/VerificationVerdict.cmake")

set(identity [["repository":"org/project","pr":"7","base":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "head":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","revision":"cccccccccccccccccccccccccccccccccccccccc",
  "request_id":"900-2","actual":"full"]])
string(CONCAT plan "{${identity}," [=[
  "mode":"change-based","reason":"component","archive_revision":"",
  "checks":{
    "core@linux-gcc-release-core":{"id":"core","configuration":"linux-gcc-release-core",
      "status":"required","scope":"ordinary","proposed":false,"actual":true,"reason":"unaffected-matrix"},
    "uia_trial@windows-clang-cl-release":{"id":"uia_trial","configuration":"windows-clang-cl-release",
      "status":"trial","scope":"ordinary","proposed":true,"actual":true,"reason":""}
  }}]=])
set(outcomes [["core@linux-gcc-release-core":"success","uia_trial@windows-clang-cl-release":"failure"]])

function(expect expected pattern)
  verification_verdict("${plan}" "{${identity}}" "[${reports}]")
  if(NOT "${verdict}" STREQUAL expected OR NOT summary MATCHES "${pattern}")
    message(FATAL_ERROR "Expected ${expected} with /${pattern}/, got '${verdict}'\n${summary}")
  endif()
endfunction()

set(reports "{${identity},\"archive_revision\":\"\",\"checks\":{${outcomes}}}")
expect(success "uia_trial.*trial.*failure")

set(good "${reports}")
foreach(outcome IN ITEMS failure cancelled skipped)
  string(REPLACE "success" "${outcome}" reports "${good}")
  expect(failure "core.*${outcome}")
endforeach()
foreach(field IN ITEMS repository pr base head revision request_id actual)
  string(JSON reports SET "${good}" "${field}" "\"stale\"")
  expect(failure "stale.*${field}")
endforeach()
string(REPLACE "900-2" "900-1" reports "${good}")
string(JSON reports SET "${reports}" actual [["selected"]])
string(REPLACE "change-based" "full" plan "${plan}")
expect(failure "stale.*request_id")
string(REPLACE "linux-gcc" "linux-clang" reports "${good}")
expect(failure "core.*missing")
set(reports "")
expect(failure "core.*missing")
set(reports "${good},${good}")
expect(failure "core.*duplicate")

# A proposed omission still needs a passing result during full execution.
set(reports "")
expect(failure "core.*unaffected-matrix.*missing")
string(REPLACE "full" "selected" identity "${identity}")
string(REPLACE "\"full\"" "\"selected\"" plan "${plan}")
string(REPLACE "\"mode\":\"selected\"" "\"mode\":\"change-based\"" plan "${plan}")
string(JSON plan SET "${plan}" checks core@linux-gcc-release-core actual false)
set(reports "{${identity},\"archive_revision\":\"\",\"checks\":{\"core@linux-gcc-release-core\":\"skipped\"}}")
expect(success "core.*unaffected-matrix.*omitted")
string(JSON plan SET "${plan}" checks core@linux-gcc-release-core reason "\"\"")
expect(failure "invalid omission")

# PR archives use the head, independently of the tested merge.
set(archive bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb)
string(REPLACE "selected" "archives" identity "${identity}")
string(CONCAT plan "{${identity},\"archive_revision\":\"${archive}\"," [=[
  "mode":"change-based","reason":"release-pr","checks":{
    "source_zip@windows-clang-cl-release":{"id":"source_zip","configuration":"windows-clang-cl-release",
      "status":"required","scope":"archive","proposed":true,"actual":true,"reason":""}}}]=])
set(reports "{${identity},\"archive_revision\":\"${archive}\",\"checks\":{\"source_zip@windows-clang-cl-release\":\"success\"}}")
expect(success "source_zip.*archive.*success")
string(JSON reports SET "${reports}" archive_revision [["cccccccccccccccccccccccccccccccccccccccc"]])
expect(failure "stale archive")

# Candidate checks are fixtures only. Keep the same SHA and request ID.
set(identity [["repository":"org/project","pr":"","base":"","head":"",
  "revision":"cccccccccccccccccccccccccccccccccccccccc","request_id":"900-2","actual":"candidate"]])
string(CONCAT plan "{${identity}," [=[
  "mode":"release-candidate","reason":"release-dispatch","archive_revision":"cccccccccccccccccccccccccccccccccccccccc",
  "checks":{"stress@windows-clang-cl-release":{"id":"stress","configuration":"windows-clang-cl-release",
    "status":"required","scope":"candidate-only","proposed":true,"actual":true,"reason":""}}}]=])
set(reports "{${identity},\"archive_revision\":\"\",\"checks\":{\"stress@windows-clang-cl-release\":\"success\"}}")
expect(success "stress.*candidate-only.*success")
string(JSON reports SET "${reports}" actual [["full"]])
expect(failure "stale actual")
set(reports "")
expect(failure "stress.*missing")
string(REPLACE "candidate" "full" identity "${identity}")
string(JSON plan SET "${plan}" actual [["full"]])
expect(failure "invalid check")
string(REPLACE "full" "candidate" identity "${identity}")

# Exercise the files exchanged by the Actions steps. No live Actions or
# repository metadata is needed, including from a release source archive.
set(ci "${CMAKE_CURRENT_LIST_DIR}/../cmake/ci")
string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/verdict_${suffix}")
file(MAKE_DIRECTORY "${root}/results")
set(ENV{GITHUB_STEP_SUMMARY} "${root}/summary")
set(ENV{GITHUB_OUTPUT} "${root}/outputs")
set(ENV{GITHUB_REPOSITORY} "org/project")
set(ENV{GITHUB_SHA} "cccccccccccccccccccccccccccccccccccccccc")
set(ENV{GITHUB_RUN_ID} 900)
set(ENV{GITHUB_RUN_ATTEMPT} 2)
set(ENV{GITHUB_WORKFLOW} Release)
set(ENV{GITHUB_EVENT_NAME} workflow_dispatch)
set(ENV{GITHUB_REF} refs/heads/main)
set(ENV{VERIFY_PR} "")
set(ENV{VERIFY_BASE} "")
set(ENV{VERIFY_HEAD} "")
set(ENV{SOURCE_SHA} "$ENV{GITHUB_SHA}")
set(ENV{VERIFY_CHECKS} [=[windows-clang-cl-release-core success source_zip
windows-clang-cl-release success source_zip]=])
set(producer "${ci}/ReportChecks.cmake")
# A checkout from another request must not be stamped with the event SHA.
find_package(Git QUIET)
if(Git_FOUND AND EXISTS "${ci}/../../.git")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DROOT=${ci}/../.." "-DOUTPUT=${root}/stale.json" -P "${producer}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  if(result STREQUAL "0" OR EXISTS "${root}/stale.json" OR NOT error MATCHES "checkout")
    message(FATAL_ERROR "Expected rejection of the mismatched checkout, got ${result} ${error}")
  endif()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${root}/results/windows.json" -P "${producer}"
  COMMAND_ERROR_IS_FATAL ANY)
if(NOT EXISTS "${root}/results/windows.json")
  message(FATAL_ERROR "Missing outcome evidence for both ZIP configurations")
endif()
file(READ "${root}/results/windows.json" windows)
foreach(key IN ITEMS source_zip@windows-clang-cl-release-core source_zip@windows-clang-cl-release)
  string(JSON observed GET "${windows}" checks "${key}")
  if(NOT observed STREQUAL "success")
    message(FATAL_ERROR "Wrong result for ${key}")
  endif()
endforeach()
set(ENV{VERIFY_CHECKS} "linux-clang-release-core success source_tar_gz")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${root}/results/linux.json" -P "${producer}"
  COMMAND_ERROR_IS_FATAL ANY)
set(PLAN "${root}/plan.json")
string(CONCAT archive_plan "{${identity}," [=[
  "mode":"release-candidate","classification":"candidate","reason":"release-dispatch",
  "archive_revision":"cccccccccccccccccccccccccccccccccccccccc",
  "checks":{
    "source_zip@windows-clang-cl-release-core":{"id":"source_zip","configuration":"windows-clang-cl-release-core",
      "status":"required","scope":"archive","proposed":true,"actual":true,"reason":""},
    "source_zip@windows-clang-cl-release":{"id":"source_zip","configuration":"windows-clang-cl-release",
      "status":"required","scope":"archive","proposed":true,"actual":true,"reason":""},
    "source_tar_gz@linux-clang-release-core":{"id":"source_tar_gz","configuration":"linux-clang-release-core",
      "status":"required","scope":"archive","proposed":true,"actual":true,"reason":""},
    "uia-stress@windows-clang-cl-release":{"id":"uia-stress","configuration":"windows-clang-cl-release",
      "status":"trial","scope":"candidate-only","proposed":true,"actual":true,"reason":""},
    "clipboard_stress@windows-clang-cl-release":{"id":"clipboard_stress","configuration":"windows-clang-cl-release",
      "status":"trial","scope":"candidate-only","proposed":true,"actual":true,"reason":""}
  }}]=])
file(WRITE "${PLAN}" "${archive_plan}")
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
set(ENV{VERIFY_NEEDS} [[{"archives":{"result":"success"},"decide":{"result":"success"}}]])

function(expect_summary expected pattern)
  file(WRITE "${root}/summary" "")
  file(WRITE "${root}/outputs" "")
  file(REMOVE "${root}/verdict.json")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DPLAN=${PLAN}" "-DRESULTS=${root}/results"
    "-DPR_RUNS=${root}/runs.json" "-DRECORD=${root}/no-record.json"
    "-DOUTPUT=${root}/verdict.json" -P "${ci}/ReportVerdict.cmake"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  file(READ "${root}/summary" displayed)
  file(READ "${root}/outputs" outputs)
  if((expected STREQUAL "success" AND NOT result STREQUAL "0") OR
     (expected STREQUAL "failure" AND result STREQUAL "0") OR
     NOT outputs MATCHES "verdict=${expected}")
    message(FATAL_ERROR "Expected ${expected} /${pattern}/, got '${displayed}' '${outputs}' ${error}")
  endif()
  foreach(required_pattern IN ITEMS "${pattern}" ${ARGN})
    if(NOT displayed MATCHES "${required_pattern}")
      message(FATAL_ERROR "Missing /${required_pattern}/ in ${expected} summary:\n${displayed}")
    endif()
  endforeach()
  file(READ "${root}/verdict.json" evidence)
  string(JSON observed GET "${evidence}" verdict)
  if(NOT observed STREQUAL expected)
    message(FATAL_ERROR "Wrong machine-readable verdict")
  endif()
endfunction()

# Both unpromoted trials are reported, and their absence does not decide.
expect_summary(success "release-candidate" "uia-stress [^\n]*trial [^\n]*missing"
  "clipboard_stress [^\n]*trial [^\n]*missing")
set(ENV{VERIFY_NEEDS} [[{"archives":{"result":"skipped"},"decide":{"result":"success"}}]])
expect_summary(failure "archives.*skipped")
set(ENV{VERIFY_DIGEST} stale)
expect_summary(failure "digest")
file(REMOVE "${PLAN}")
expect_summary(failure "Missing plan")
# A consistent digest and green job conclusions do not excuse a truncated
# plan or the replacement of the entire ordinary inventory by PR archives.
set(ENV{GITHUB_WORKFLOW} Core)
set(ENV{GITHUB_EVENT_NAME} pull_request)
set(ENV{VERIFY_PR} 7)
set(ENV{VERIFY_BASE} "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")
set(ENV{VERIFY_HEAD} "$ENV{GITHUB_SHA}")
set(ENV{PREVIEW_FULL} false)
set(ENV{GITHUB_RUN_NUMBER} 41)
set(earlier [[{"id":900,"run_attempt":2,"run_number":41,
  "display_title":"PR #7 / cccccccccccccccccccccccccccccccccccccccc / preview"}]])
file(WRITE "${root}/runs.json" "[${earlier}]")
set(ENV{VERIFY_NEEDS} [[{"verification-preview":{"result":"success"},"core":{"result":"success"},
  "combined":{"result":"success"},"windows-cl":{"result":"success"},"analysis":{"result":"success"},
  "linux":{"result":"success"},"render":{"result":"success"},"archives":{"result":"success"}}]])
foreach(file IN ITEMS "${PLAN}" "${root}/results/windows.json" "${root}/results/linux.json")
  if(file STREQUAL PLAN)
    set(data "${archive_plan}")
    string(JSON data SET "${data}" mode [["full"]])
    string(JSON data SET "${data}" classification [["full"]])
    string(JSON data SET "${data}" reason [["comparison-unavailable"]])
  else()
    file(READ "${file}" data)
  endif()
  string(JSON data SET "${data}" pr [["7"]])
  string(JSON data SET "${data}" head "\"$ENV{VERIFY_HEAD}\"")
  string(JSON data SET "${data}" base "\"$ENV{VERIFY_BASE}\"")
  string(JSON data SET "${data}" actual [["full"]])
  file(WRITE "${file}" "${data}")
endforeach()
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
expect_summary(failure "inventory")

# Even a completely successful earlier run cannot finish a newer full
# request. Re-running the old workflow increments only its attempt.
execute_process(COMMAND "${CMAKE_COMMAND}" "-DROOT=${root}" -DCMAKE_DISABLE_FIND_PACKAGE_Git=ON
  -DEVENT=pull_request -DWORKFLOW=Core -DREPOSITORY=org/project -DPR=7 -DREQUEST_ID=900-2
  "-DREVISION=$ENV{GITHUB_SHA}" "-DBASE=$ENV{VERIFY_BASE}" "-DHEAD=$ENV{VERIFY_HEAD}"
  "-DPLAN=${PLAN}" -P "${ci}/PreviewVerification.cmake" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
file(READ "${PLAN}" full_plan)
string(JSON checks GET "${full_plan}" checks)
string(JSON count LENGTH "${checks}")
set(green "{}")
set(exceptions package_cross_compiler@linux-clang-release-core package_cross_compiler@linux-gcc-release-core
  package_cross_compiler@windows-cl-release-core)
math(EXPR last "${count} - 1")
foreach(i RANGE ${last})
  string(JSON key MEMBER "${checks}" ${i})
  string(JSON scope GET "${checks}" "${key}" scope)
  string(JSON status GET "${checks}" "${key}" status)
  if(scope STREQUAL "ordinary" AND status STREQUAL "required" AND NOT key IN_LIST exceptions)
    string(JSON green SET "${green}" "${key}" [["success"]])
  endif()
endforeach()
string(JSON report SET "${full_plan}" archive_revision [[""]])
string(JSON report SET "${report}" checks "${green}")
file(WRITE "${root}/results/ordinary.json" "${report}")
expect_summary(success "comparison-unavailable")

# Drive the shared reporter with the desktop workflow rows. The required
# inventory above supplies the rest of the successful run.
file(STRINGS "${ci}/../../.github/workflows/linux.yml" workflow_rows)
set(trials native_clipboard renderer_session focus_layout)
set(ids linux_clipboard_transfer linux_renderer_session linux_focus_layout)
set(outcomes failure skipped success)
set(missing_patterns "")
set(outcome_patterns "")
foreach(compiler IN ITEMS clang gcc)
  foreach(id outcome IN ZIP_LISTS ids outcomes)
    set(row "${id} . linux-${compiler}-release . ordinary . trial . run .")
    list(APPEND missing_patterns "${row} missing")
    list(APPEND outcome_patterns "${row} ${outcome}")
  endforeach()
endforeach()
expect_summary(success ${missing_patterns})

set(ENV{SOURCE_SHA} "")
foreach(compiler IN ITEMS clang gcc)
  set(rows "")
  foreach(step id outcome IN ZIP_LISTS trials ids outcomes)
    set(mapping "linux-\${{ matrix.compiler }}-release \${{ steps.${step}.outcome }} ${id}")
    set(found "")
    foreach(line IN LISTS workflow_rows)
      string(STRIP "${line}" line)
      if(line STREQUAL mapping)
        set(found "${line}")
      endif()
    endforeach()
    if(found STREQUAL "")
      message(FATAL_ERROR "Linux desktop report is missing mapping for ${step}: ${mapping}")
    endif()
    string(REPLACE "\${{ matrix.compiler }}" "${compiler}" row "${found}")
    string(REPLACE "\${{ steps.${step}.outcome }}" "${outcome}" row "${row}")
    string(APPEND rows "${row}\n")
  endforeach()
  set(ENV{VERIFY_CHECKS} "${rows}")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${root}/results/trials-${compiler}.json" -P "${producer}"
    COMMAND_ERROR_IS_FATAL ANY)
endforeach()
expect_summary(success ${outcome_patterns})

# A failed ThreadSanitizer trial is listed and does not change the verdict.
set(mapping "linux-clang-tsan \${{ job.status }} thread_sanitizer")
set(found "")
foreach(line IN LISTS workflow_rows)
  string(STRIP "${line}" line)
  if(line STREQUAL mapping)
    set(found "${mapping}")
  endif()
endforeach()
if(found STREQUAL "")
  message(FATAL_ERROR "Linux ThreadSanitizer report is missing: ${mapping}")
endif()
string(REPLACE "\${{ job.status }}" "failure" row "${found}")
set(ENV{VERIFY_CHECKS} "${row}")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${root}/results/trials-tsan.json" -P "${producer}"
  COMMAND_ERROR_IS_FATAL ANY)
expect_summary(success "thread_sanitizer . linux-clang-tsan . ordinary . trial . run . failure")
file(REMOVE "${root}/results/trials-tsan.json")
file(REMOVE "${root}/results/trials-clang.json" "${root}/results/trials-gcc.json")
file(READ "${root}/verdict.json" evidence)
# A complete Clang run and eight GCC passes cannot cover a missing or
# unsuccessful ninth GCC result. Keep the ordinary plan and its request.
set(key settings_startup_linux@linux-gcc-release)
string(JSON incomplete REMOVE "${report}" checks "${key}")
file(WRITE "${root}/results/ordinary.json" "${incomplete}")
expect_summary(failure "settings_startup_linux . linux-gcc-release . ordinary . required . run . missing")
foreach(status IN ITEMS skipped cancelled failure)
  string(JSON changed SET "${report}" checks "${key}" "\"${status}\"")
  file(WRITE "${root}/results/ordinary.json" "${changed}")
  expect_summary(failure "settings_startup_linux . linux-gcc-release . ordinary . required . run . ${status}")
endforeach()
string(JSON stale SET "${report}" revision "\"$ENV{VERIFY_BASE}\"")
file(WRITE "${root}/results/ordinary.json" "${stale}")
expect_summary(failure "linux_fonts . linux-clang-release . ordinary . required . run . stale revision")
file(WRITE "${root}/results/ordinary.json" "${report}")
foreach(key IN LISTS exceptions)
  string(JSON row GET "${checks}" "${key}")
  string(JSON outcome GET "${evidence}" outcomes "${key}")
  expect_package_exception("${key}" "${row}" "${outcome}")
endforeach()
string(JSON incorrect SET "${report}" checks package_cross_compiler@linux-gcc-release-core [["success"]])
file(WRITE "${root}/results/ordinary.json" "${incorrect}")
expect_summary(failure "package_cross_compiler . linux-gcc-release-core .*invalid exception")
foreach(preset IN ITEMS windows-clang-cl-debug-core windows-clang-cl-release-core windows-clang-cl-release)
  string(JSON skipped SET "${report}" checks "package_cross_compiler@${preset}" [["skipped"]])
  file(WRITE "${root}/results/ordinary.json" "${skipped}")
  expect_summary(failure "package_cross_compiler . ${preset} . ordinary . required . run . skipped")
endforeach()
file(WRITE "${root}/results/ordinary.json" "${report}")
# Every trial stays visible without joining the required set. Separate
# workflows report on their own runs; Render rows come through its report.
set(rows "")
foreach(id IN ITEMS default_settings_trial demo_interaction_trial pointer_trial axe_windows_trial)
  list(APPEND rows "${id} . windows-clang-cl-release . ordinary . trial . run . reported separately")
endforeach()
foreach(id IN ITEMS pr03_font_trial pr04_gallery_trial)
  list(APPEND rows "${id} . windows-clang-cl-release . ordinary . trial . run . missing")
endforeach()
expect_summary(success ${rows} "pointer-trial[.]yml" "axe-windows[.]yml" "demo-interaction-trial[.]yml"
  "default-settings-trial[.]yml")
file(READ "${CMAKE_CURRENT_LIST_DIR}/../.github/workflows/render.yml" render)
foreach(mapping IN ITEMS
    "windows-clang-cl-release \${{ steps.pr03.outcome }} pr03_font_trial"
    "windows-clang-cl-release \${{ steps.gallery.outcome != 'success' && steps.gallery.outcome || steps.gallery_verify.outcome }} pr04_gallery_trial")
  string(FIND "${render}" "${mapping}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Render report is missing the trial mapping: ${mapping}")
  endif()
endforeach()
foreach(status IN ITEMS failure skipped cancelled)
  string(JSON changed SET "${report}" checks pr03_font_trial@windows-clang-cl-release "\"${status}\"")
  file(WRITE "${root}/results/ordinary.json" "${changed}")
  expect_summary(success "pr03_font_trial . windows-clang-cl-release . ordinary . trial . run . ${status}")
endforeach()
string(JSON stale SET "${report}" revision "\"$ENV{VERIFY_BASE}\"")
string(JSON stale SET "${stale}" checks "{\"pr04_gallery_trial@windows-clang-cl-release\":\"success\"}")
file(WRITE "${root}/results/stale-trial.json" "${stale}")
file(WRITE "${root}/results/ordinary.json" "${report}")
expect_summary(success "pr04_gallery_trial . windows-clang-cl-release . ordinary . trial . run . stale revision")
file(REMOVE "${root}/results/stale-trial.json")

set(forced [[{"id":901,"run_attempt":1,"run_number":42,
  "display_title":"PR #7 / cccccccccccccccccccccccccccccccccccccccc / ci:full"}]])
file(WRITE "${root}/runs.json" "[${forced},${earlier}]")
expect_summary(failure "superseded")
file(WRITE "${root}/runs.json" "[]")
expect_summary(failure "Missing current PR request")
string(JSON newer SET "${forced}" display_title [["PR #7 / dddddddddddddddddddddddddddddddddddddddd / ci:full"]])
file(WRITE "${root}/runs.json" "[${earlier},${newer}]")
expect_summary(failure "superseded")
string(JSON other SET "${forced}" display_title [["PR #70 / cccccccccccccccccccccccccccccccccccccccc / ci:full"]])
string(JSON ignored SET "${forced}" display_title [["Ignored label"]])
file(WRITE "${root}/runs.json" "[${other},${ignored},${earlier}]")
expect_summary(success "comparison-unavailable")

# Reopening without the label cannot lower the bar for the same revision.
set(ENV{GITHUB_RUN_NUMBER} 43)
string(JSON reopened SET "${earlier}" run_number 43)
file(WRITE "${root}/runs.json" "[${reopened},${newer}]")
expect_summary(success "comparison-unavailable")
file(WRITE "${root}/runs.json" "[${reopened},${forced}]")
expect_summary(failure "requires ci:full")

# The new request needs its own full plan and every extra required check.
set(ENV{GITHUB_RUN_NUMBER} 42)
set(ENV{GITHUB_RUN_ID} 901)
set(ENV{GITHUB_RUN_ATTEMPT} 1)
set(ENV{PREVIEW_FULL} true)
file(WRITE "${root}/runs.json" "[${forced},${earlier}]")
expect_summary(failure "stale request_id")
string(JSON full_plan SET "${full_plan}" request_id [["901-1"]])
string(JSON full_plan SET "${full_plan}" reason [["forced-full"]])
file(WRITE "${PLAN}" "${full_plan}")
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
expect_summary(failure "stale request_id")
foreach(producer IN ITEMS windows linux ordinary)
  set(path "${root}/results/${producer}.json")
  file(READ "${path}" result)
  string(JSON result SET "${result}" request_id [["901-1"]])
  file(WRITE "${path}" "${result}")
endforeach()
expect_summary(success "ci:full")
string(JSON wrong_override SET "${full_plan}" reason [["manual-full"]])
file(WRITE "${PLAN}" "${wrong_override}")
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
expect_summary(failure "Invalid ordinary plan")
file(WRITE "${PLAN}" "${full_plan}")
file(SHA256 "${PLAN}" digest)
set(ENV{VERIFY_DIGEST} "${digest}")
set(extra consumer_example@windows-clang-cl-debug-core)
string(JSON failed SET "${result}" checks "${extra}" [["failure"]])
file(WRITE "${path}" "${failed}")
expect_summary(failure "consumer_example . windows-clang-cl-debug-core . ordinary . required . run . failure")
string(JSON missing REMOVE "${result}" checks "${extra}")
file(WRITE "${path}" "${missing}")
expect_summary(failure "consumer_example . windows-clang-cl-debug-core . ordinary . required . run . missing")

# A PR without a valid plan cannot claim that archives were inapplicable.
file(REMOVE "${PLAN}")
set(ENV{VERIFY_NEEDS} [[{"verification-preview":{"result":"failure"},"archives":{"result":"skipped"}}]])
expect_summary(failure "archives was skipped")
file(READ "${root}/summary" displayed)
if(displayed MATCHES "No archive input changed" OR NOT displayed MATCHES "$ENV{GITHUB_SHA}")
  message(FATAL_ERROR "Missing plan must leave the revision and unexplained skip visible")
endif()
file(REMOVE_RECURSE "${root}")
