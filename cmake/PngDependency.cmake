# LodePNG is compiled into the opt-in Testing archive.
set(lodepng_commit fd467c099360e7f35e9be8a5d5041d91f7d2f905)
set(lodepng_archive "${PROJECT_SOURCE_DIR}/third_party/lodepng.tar.gz")
file(SHA256 "${lodepng_archive}" lodepng_hash)
if(NOT lodepng_hash STREQUAL "f4bd50b5d4e33cbe5dc4af1f8fa8c238f5bbdab2f1d591e10817879ccdf70a67")
  message(FATAL_ERROR "LodePNG source checksum mismatch")
endif()
file(ARCHIVE_EXTRACT INPUT "${lodepng_archive}" DESTINATION "${PROJECT_BINARY_DIR}/sources"
  PATTERNS "lodepng-${lodepng_commit}/lodepng.cpp" "lodepng-${lodepng_commit}/lodepng.h"
           "lodepng-${lodepng_commit}/LICENSE")
set(lodepng_SOURCE "${PROJECT_BINARY_DIR}/sources/lodepng-${lodepng_commit}")
