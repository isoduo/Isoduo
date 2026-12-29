# GoogleTest populates this list at CTest discovery time.
foreach(name IN ITEMS core_regressions ${isoduo_host_claim_tests_TESTS})
  set_tests_properties("${name}" PROPERTIES
    LABELS "primary_core;thread_sanitizer" TIMEOUT 60
    ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1:exitcode=66"
    FIXTURES_REQUIRED tsan_runtime)
endforeach()
