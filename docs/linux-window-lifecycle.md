# Linux window lifecycle trial

The Linux desktop jobs run the ordinary `linux_lifecycle` trial on Clang
and GCC Release. It follows Linux impact in the PR preview and runs during
full verification and fallback. Keep full execution enabled. The trial
cannot satisfy or replace any required check.

## Reproduce

Use the desktop build prerequisites and Mesa software OpenGL. Install
`xvfb xauth openbox wmctrl xdotool sway wtype`. Run as a non-root user.

```
cmake --workflow --preset linux-clang-release
cmake -DBUILD_DIR=build/linux-clang-release -P cmake/ci/TestLinuxLifecycle.cmake
ctest --test-dir build/linux-clang-release -V -R '^linux_lifecycle_wayland_program$'
```

Repeat with `linux-gcc-release`. The trial runs eight cases serially and
checks the fresh JUnit report for every name and completed status. A
capability skip leaves the trial incomplete. Inspect the setup diagnostic
before classifying a failure as a product regression.

For other desktop tests, run
`build/linux-clang-release/isoduo_linux_session x11 30 command [arguments...]`
or substitute `wayland`.
The timeout in seconds includes session startup and command execution.
Use a short, writable local TMPDIR for Unix sockets. The command gets a
private home, runtime directory and software graphics. Start any needed
services inside it, for example with `dbus-run-session --`. The launcher
returns the command status, 77 when a session program is not installed, 1
when the session cannot start or 124 for a timeout. Keep helpers in the
session process group.

## Evidence and limits

* On Xvfb with Openbox and on headless Sway with XWayland disabled,
  `close` vetoes a window-manager close, accepts one keyboard activation
  on the same Web window, then accepts the next close. `program` instead
  closes inside that second callback and returns a veto. Require two
  callbacks, successful return, native window release and process exit.
* Material `wrapper` accepts one activation and one window-manager close
  via `runDesktop`. Require the requested native backend, window identity,
  one callback and successful return and exit.
* Each `session` case checks isolation and cleanup on success, backend
  mismatch and timeout. It also requests the unavailable native backend
  while its alternative is live and requires a structured startup failure.
* The [coverage map](acceptance-coverage.md) keeps protocol fixtures,
  these virtual displays and physical sessions separate. Keep repeating
  the three close sequences on Xfce/Xorg and GNOME Wayland pending matching
  evidence and owner review. Physical input, shell policy, real desktop
  services, device drivers and pre-publication verification remain open.

Before promotion require 20 consecutive distinct eligible hosted revisions
with complete first attempts in both configurations, with no retries,
skips, timeouts, leaks or failures. Preserve the SHA, run attempt, compiler,
JUnit output and logs. Investigate any failure before restarting the count.
This criterion is independent of the PR selection and UIA trials.

Reuse the two desktop builds. The additional cost per compiler is installing
the session tools, two small test executables, six native runs and two
session fixtures including a six-second timeout apiece. Read it in the Linux
desktop clang and gcc jobs from `Install virtual desktop trial tools` and
`Trial native X11 and Wayland window closure`; `Build desktop` includes the two
executables. Record setup and test durations separately on the ticket, not
here. No checklist step is retired.
