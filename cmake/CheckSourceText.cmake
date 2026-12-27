# Tag each byte so matches stay on byte boundaries, including after NULs.
# Restrict the second byte for E0/ED/F0/F4 to exclude overlong encodings,
# UTF-16 surrogates and values above U+10FFFF.
function(check_source_text path bytes check_cpp_strings)
  set(tail "x[89ab][0-9a-f]")
  string(CONCAT scalar
    "x[0-7][0-9a-f]|"
    "x(c[2-9a-f]|d[0-9a-f])${tail}|"
    "x(e0x[ab][0-9a-f]|edx[89][0-9a-f]|e[1-9abcef]${tail})${tail}|"
    "x(f0x[9ab][0-9a-f]|f[1-3]${tail}|f4x8[0-9a-f])${tail}${tail}")
  string(REGEX REPLACE "${scalar}" "" invalid "${bytes}")
  if(NOT invalid STREQUAL "")
    message(SEND_ERROR "${path}: not valid UTF-8")
    return()
  endif()

  if(NOT bytes MATCHES "xefxbfxbd" AND
     NOT (check_cpp_strings AND bytes MATCHES "x3fx3fx3f"))
    return()
  endif()
  string(REPLACE "x0a" ";" lines "${bytes}")
  set(number 0)
  foreach(line IN LISTS lines)
    math(EXPR number "${number} + 1")
    if(line MATCHES "xefxbfxbd")
      message(SEND_ERROR "${path}:${number}: U+FFFD replacement character")
    endif()
    if(check_cpp_strings AND line MATCHES "x3fx3fx3f")
      string(REPLACE "x22" "\"" quoted "${line}")
      if(quoted MATCHES "\"[^\"]*x3fx3fx3f")
        message(SEND_ERROR "${path}:${number}: three or more question marks inside a string literal")
      endif()
    endif()
  endforeach()
endfunction()
