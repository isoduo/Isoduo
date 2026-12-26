cmake_minimum_required(VERSION 3.25)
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
