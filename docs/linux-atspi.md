# Linux AT-SPI verification

Build the Linux desktop targets with Clang or GCC. Install D-Bus session
tools, AT-SPI services, Xvfb, xauth, Openbox and Sway. Run as a non-root
user with a short writable local temporary directory.

```sh
cmake --workflow --preset linux-clang-release
cmake -DBUILD_DIR=build/linux-clang-release -P cmake/ci/TestLinuxAtSpi.cmake
```

The CMake entry runs ten cases serially and checks the fresh JUnit
inventory for each backend and scenario. Repeat for `linux-gcc-release`.
The report records the run's SHA and compiler configuration in the
command output. An unavailable display or AT-SPI service in a case
that requires it leaves the inventory incomplete.

The client discovers the host through the real session accessibility
registry. It checks the order, source and payload of queued text
changes, two distinct menu lifetimes and stale-object rejection across
field replacement. One control invokes a fixture that produces no text
edits while the registry and host stay live. The other runs without an
accessibility service. The shared session launcher owns the process
group and bounds setup, execution and teardown.

The Linux desktop workflow runs this suite as an advisory trial on Clang
and GCC, with JUnit and context artifacts identified by revision, run,
attempt and compiler. The `linux_atspi_inventory` fixture exercises the
report validator without a display. It checks missing, skipped and failed
cases, including runs with a stale passing report.

Before promotion require 20 consecutive distinct hosted revisions with
complete first attempts under both compilers. Preserve each run's SHA,
configuration, first result and JUnit output. Investigate any failure,
skip, timeout or leak before restarting the count.

Reuse the Linux desktop builds. Per compiler, the added runner cost is
one small client build and ten isolated session starts, including two
half-second waits. Measure total duration on the first hosted run.
The virtual sessions cover accessibility protocol behavior with real
registry services and software graphics. External assistive-tool
behavior, coordinate checks and pre-publication real desktop
verification still require their existing platform evidence.
