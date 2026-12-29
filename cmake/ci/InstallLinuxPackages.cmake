cmake_minimum_required(VERSION 3.25)

if(ATSPI_TRIAL)
  execute_process(COMMAND sudo apt-get install -y --no-install-recommends
    at-spi2-core COMMAND_ERROR_IS_FATAL ANY)
  return()
endif()

if(LIFECYCLE_TRIAL)
  execute_process(COMMAND sudo apt-get install -y --no-install-recommends
    openbox wmctrl xdotool sway wtype COMMAND_ERROR_IS_FATAL ANY)
  return()
endif()

set(packages clang-tidy clang-tools)
if(COVERAGE)
  list(APPEND packages clang llvm libclang-rt-dev)
endif()
if(SANITIZERS)
  list(APPEND packages llvm libclang-rt-dev dbus)
endif()
if(DESKTOP)
  list(APPEND packages
    pkg-config libegl-dev libx11-dev libx11-xcb-dev libxcb1-dev
    libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev
    libfontconfig-dev libglib2.0-dev libpango1.0-dev libgtk-3-dev dbus-daemon)
endif()
if(RENDER_TESTS)
  list(APPEND packages libegl-mesa0 libgl1-mesa-dri mesa-vulkan-drivers xauth xvfb)
endif()
execute_process(COMMAND sudo apt-get update COMMAND_ERROR_IS_FATAL ANY)
execute_process(
  COMMAND sudo apt-get install -y --no-install-recommends ${packages}
  COMMAND_ERROR_IS_FATAL ANY)

if("$ENV{ISODUO_USE_CCACHE}" STREQUAL "true")
  execute_process(COMMAND sudo apt-get install -y --no-install-recommends ccache
    RESULT_VARIABLE installed)
  if(installed STREQUAL "0")
    file(APPEND "$ENV{GITHUB_ENV}"
      "ISODUO_COMPILER_CACHE=$ENV{RUNNER_TEMP}/isoduo-ccache\n"
      "CCACHE_STATSLOG=$ENV{RUNNER_TEMP}/compiler.stats\n")
  else()
    message(STATUS "Optional ccache installation failed, compiling normally")
  endif()
endif()
