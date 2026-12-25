cmake_minimum_required(VERSION 3.25)

# Runs PROGRAM against an X server of its own, so that it may change root window state and no events from a real
# desktop reach it. ISODUO_ISOLATED_X11 tells the program that this is such a session.
find_program(XVFB_RUN xvfb-run)
if(NOT XVFB_RUN)
  message(FATAL_ERROR "xvfb-run is required (Ubuntu packages xvfb and xauth)")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET XDG_SESSION_TYPE=x11
    XMODIFIERS=@im=none LIBGL_ALWAYS_SOFTWARE=1 ISODUO_ISOLATED_X11=1
    "${XVFB_RUN}" -a -s "-screen 0 1280x1024x24 -noreset" "${PROGRAM}" ${ARGUMENT}
  COMMAND_ERROR_IS_FATAL ANY)
