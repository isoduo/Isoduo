# Linux focus, layout and shutdown verification

The Linux desktop workflow runs these cases in the existing Clang and GCC
Release desktop jobs. The cases share the [virtual desktop launcher](linux-window-lifecycle.md).
Each case gets a new Xvfb/Openbox or headless Sway session and requests OpenGL
or Vulkan explicitly. These are the four configurations under verification.
An unavailable session or renderer leaves its configuration incomplete.

Run the same inventory on a configured Linux desktop build with the virtual
desktop tools installed:

```
cmake -DBUILD_DIR=build/linux-clang-release -P cmake/ci/TestLinuxFocusLayout.cmake
```

Repeat with the GCC build. The driver runs 40 cases serially. It checks the
individual outcomes in a fresh JUnit report. The workflow retains that report
by source SHA, compiler, run ID and run attempt. Before running any trial
tests, CI requires a clean build from that SHA, run and attempt configured
with the requested Linux Release desktop preset. The report and step outcome together
show whether a run was complete. An absent artifact, skipped or cancelled step,
or mismatched revision or attempt cannot establish coverage.

| Cases | Repeatable step covered | Remaining real-platform work |
| --- | --- | --- |
| Focus reveal | Move focus from application code to a button outside the initial viewport. Check that its full bounds enter the client area and that it owns focus. | Check physical input, window activation and compositor interaction on the release platforms. |
| Retained and invalid initial layout | Remove a component to invalidate layout. Check the last successful geometry or blank initial presentation, diagnostic delivery and recovery to the replacement page. | Keep real-platform verification for rendering and presentation on the target driver and display. |
| Command, page, posted work, close and renderer exceptions, first cause, event dispatch | Stop the environment, preserve the first diagnostic, suppress queued work and later callbacks, and tear down the window before returning. | Keep real-platform driver recovery verification. Injected failure covers the framework response. |

Before considering promotion, require 20 consecutive distinct eligible hosted
revisions with complete first attempts in both compiler configurations and no
skips, timeouts or failures. Investigate any failure before restarting the
count. Keep the existing safeguards and author verification in place.

The cases reuse both desktop builds and the lifecycle tool installation. The
incremental runner cost is 40 serial session startups and probes per compiler.
Read it in the Linux desktop clang and gcc jobs from the duration of
`Trial Linux focus, layout and shutdown` and the artifact upload after it. The
JUnit suite time in that artifact is the test share. Record the values on the
ticket, not here.
