# Linux renderer session trial

The Linux desktop Clang and GCC Release jobs each run 12 first-attempt
cases. The existing native renderer sweep has its own step and verdict.
The trial uses a new Xvfb/Openbox or headless Sway session per case, with
Mesa software OpenGL or Vulkan lavapipe. Each combination runs the
frame and recovery probe, native fault sweep and retained-layout probe.

Run `cmake -DPRESET=linux-clang-release -P cmake/ci/TestLinuxRendererSession.cmake`
after building that preset and installing the virtual session tools. Use
`linux-gcc-release` for the GCC run. The hosted trial checks the build
revision and configuration and uploads a TSV keyed by SHA, preset, run,
attempt and case. Keep the workflow log with the TSV to retain the first
failed fault row and setup diagnostics. An unavailable capability has a
separate verdict. Missing, stale, skipped or cancelled trials supply no
passing evidence.

Before promotion, require 20 consecutive distinct eligible hosted
revisions with all 12 cases passing on the first attempt in both
configurations. Investigate failures and restart the count after resolution.
Keep this count independent of the lifecycle and PR selection trials.

The trial reuses the desktop build and the lifecycle tool installation.
It adds 12 desktop launches per compiler, each with a 240-second watchdog.
Record the hosted step duration for both configurations before promotion.
Physical presentation, live compositor timing, hardware recovery and
pre-release author verification remain separate acceptance steps.
