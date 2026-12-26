cmake_minimum_required(VERSION 3.25)

function(import_package build config destination)
  set(bundle "$ENV{ISODUO_PACKAGE_ARTIFACTS}/${config}")
  if(NOT EXISTS "${bundle}/manifest.txt")
    message(FATAL_ERROR "Missing package manifest for ${config}")
  endif()
  file(COPY "${bundle}/prefix/" DESTINATION "${destination}")
endfunction()
