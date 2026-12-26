cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/VerificationVerdict.cmake" OPTIONAL)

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
  if(COMMAND verification_verdict)
    verification_verdict("${plan}" "{${identity}}" "[${reports}]")
  endif()
  if(NOT "${verdict}" STREQUAL expected OR NOT summary MATCHES "${pattern}")
    message(FATAL_ERROR "Expected ${expected} with /${pattern}/, got '${verdict}'\n${summary}")
  endif()
endfunction()

set(reports "{${identity},\"archive_revision\":\"\",\"checks\":{${outcomes}}}")
expect(success "uia_trial.*trial.*failure")
