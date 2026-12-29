include("${CMAKE_CURRENT_LIST_DIR}/../cmake/ci/VerificationPlan.cmake")
is_commit_id(valid "${REVISION}")
if(NOT valid OR NOT BUILD)
  message(FATAL_ERROR "Supply BUILD and the full expected REVISION")
endif()
file(READ "${BUILD}/source-revision.txt" source)
file(READ "${BUILD}/package-identity-Release.txt" identity)
if(NOT source STREQUAL "commit=${REVISION}\ndirty=false\n" OR
   NOT identity MATCHES "^platform=Windows-" OR NOT identity MATCHES "\ncompiler=Clang\n" OR
   NOT identity MATCHES "\nfrontend=MSVC\n" OR NOT identity MATCHES "\nconfiguration=Release\ndesktop=ON\n")
  message(FATAL_ERROR "Presentation evidence requires a clean windows-clang-cl-release build of ${REVISION}")
endif()
