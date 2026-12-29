# Compile the production source in isolation, then deliberately expose forbidden definitions.
function(check_confirmation_dependency name preamble expected_diagnostic)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  try_compile(compiled
    SOURCE_FROM_CONTENT "${name}.cpp" "${preamble}\n#include \"confirmation_groups.cpp\"\n"
    CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${PROJECT_SOURCE_DIR}/src;${PROJECT_SOURCE_DIR}/include;${PROJECT_BINARY_DIR}/generated/include"
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    NO_CACHE OUTPUT_VARIABLE output)
  if(expected_diagnostic)
    if(compiled OR NOT output MATCHES "${expected_diagnostic}")
      message(FATAL_ERROR "${name}: expected compiler rejection with ${expected_diagnostic}\n${output}")
    endif()
  elseif(NOT compiled)
    message(FATAL_ERROR "${name}: isolated confirmation implementation failed to compile\n${output}")
  endif()
endfunction()

check_confirmation_dependency(confirmation_isolated "" "")
check_confirmation_dependency(confirmation_private_ui "#include \"core_internal.hpp\""
  "Confirmation groups must not see private UI state")
check_confirmation_dependency(confirmation_concrete_field "#include \"components/text_field_state.hpp\""
  "Confirmation groups must not see concrete text field state")
