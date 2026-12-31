# Linux renderer session trial

The Linux desktop Clang and GCC Release jobs each run 26 first-attempt
cases. The existing native renderer sweep has its own step and verdict.
The trial uses a new Xvfb/Openbox or headless Sway session per case, with
Mesa software OpenGL or Vulkan lavapipe. Each of the four protocol and renderer
combinations runs six probes: frames and recovery (`frames`), the native fault
sweep (`fault-sweep`), retained layout (`layout-retained`), a pause during frame
layout (`pause-during-frame-layout`), frame handoff (`frame-handoff`) and a stop
from a frame callback (`frame-stop`). Both Vulkan combinations also run the
first image acquisition retry (`first-acquire-retry`).

Run `cmake -DPRESET=linux-clang-release -P cmake/ci/TestLinuxRendererSession.cmake`
after building that preset and installing the virtual session tools. Use
`linux-gcc-release` for the GCC run. The hosted trial checks the build
revision and configuration and uploads a TSV keyed by SHA, preset, run,
attempt and case. Keep the workflow log with the TSV to retain the first
failed fault row and setup diagnostics. An unavailable capability has a
separate verdict. Missing, stale, skipped or cancelled trials supply no
passing evidence.

Before promotion, require 20 consecutive distinct eligible hosted
revisions with all 26 cases passing on the first attempt in both
configurations. Investigate failures and restart the count after resolution.
Keep this count independent of the lifecycle and PR selection trials.

The trial reuses the desktop build and the lifecycle tool installation.
It adds 26 desktop launches per compiler, each with a 240-second watchdog.
Read its cost in the Linux desktop clang and gcc jobs from the durations of
`Verify renderer trial reporting controls`, `Trial isolated Linux renderer
sessions` and `Upload renderer session trial verdicts`. Record the values for
both configurations on the ticket before promotion.
Physical presentation, live compositor timing, hardware recovery and
pre-release author verification remain separate acceptance steps.
