cmake_minimum_required(VERSION 3.25)

set(required
  showcase-web-light
  showcase-material-dark
  showcase-material-light-start
  showcase-material-light-midpoint
  showcase-material-light-end
  settings-web-dark
  settings-web-high-contrast
  settings-material-high-contrast-wide
  settings-material-high-contrast-narrow)
if(NOT CMAKE_SCRIPT_MODE_FILE)
  return()
endif()
foreach(row IN LISTS required)
  if(NOT EXISTS "${SCENE}/${row}.png")
    message(SEND_ERROR "Missing reviewed visual reference: ${row}.png")
  endif()
endforeach()
foreach(frame start midpoint end)
  set(image "${SCENE}/showcase-material-light-${frame}.png")
  if(EXISTS "${image}")
    file(SHA256 "${image}" hash)
    if(hash IN_LIST frame_hashes)
      message(SEND_ERROR "Slider animation frame ${frame} duplicates another checkpoint")
    endif()
    list(APPEND frame_hashes "${hash}")
  endif()
endforeach()
