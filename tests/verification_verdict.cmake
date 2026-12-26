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
