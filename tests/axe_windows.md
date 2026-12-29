# Axe.Windows trial

This opt-in Windows desktop test exercises the two UI Automation test hosts
in [the accessibility inventory](../docs/acceptance-coverage.md). The ordinary
`uia_demo_web` and `uia_demo_material` tests retain UA01–UA07. UIA18 stays in
`uia_web` and `uia_material`. Neither those results nor the separate optional
UIA trial count as a scan.

Use a clean checkout and a dedicated interactive Windows x64 desktop, without
other desktop tests or input. In the x64 Visual Studio developer environment,
supply the [AxeWindowsCLI-2.4.2.zip release asset](https://github.com/microsoft/axe-windows/releases/tag/v2.4.2).
The test verifies the archive and extracted executable against the SHA-256
pins in [the runner](axe_windows.cmake). Configuration and ordinary
tests need no download. Use a separate build tree so the opt-in test stays
out of ordinary runs.

```
cmake --preset windows-clang-cl-release -B build/axe -DISODUO_AXE_ARCHIVE:FILEPATH=/path/to/AxeWindowsCLI-2.4.2.zip
cmake --build build/axe --target isoduo_axe_windows isoduo_uia_host isoduo_uia_demo_host
ctest --test-dir build/axe --no-tests=error --output-on-failure -R "^axe_windows_(demo_states|fixture)$"
ctest --test-dir build/axe --no-tests=error --output-on-failure -R "^axe_windows_trial$"
```

The ordinary Windows desktop build runs the offline evidence fixture and
a windowless check that the Items dialog cannot count as the plain Items
page. The trial creates a fresh
host per scan and targets only that process and window. The foreground
window and exactly one host state must match both before and after Axe runs.
The numeric probes are zero-based in the order below for both Web and Material.

| Host | Ordered states |
| --- | --- |
| Showcase | v01, region, v02, v03, dialog |
| Settings demo | general, items, appearance, about, items-dialog, delete-dialog, close-dialog, font-open |

For V03 and its dialog the launcher pauses the activity indicator through
its button so the UIA tree can be read without continuous repainting. The
indicator remains in the scan. Retain the active-animation checks separately.

Retain each attempt separately under `axe/<attempt>/evidence` in the build
tree. `request.txt` records the full revision, configuration, attempt and
tool hashes. `scans.txt` records each appearance, host, state, both probes
and exit codes. Match each key with its CLI log and nonempty `.a11ytest`.
Expect exactly one zero-error summary per scan and no exclusions. An
unavailable foreground desktop or missing tool blocks coverage. A failed
probe, tool error or finding fails the trial. Keep local records private.
For hosted evidence retain the matching request, scan records, exclusions
and per-state artifacts even on failure. A skipped, cancelled or incomplete
run earns no credit.

The advisory **Axe.Windows trial** workflow runs on a separate Windows
runner for PR updates, the `ci:full` label, and pushes to main and tags.
Its manual dispatch runs the same trial. All selected events run the full
26-state inventory, including when PR change information is unavailable.
The workflow configures clang-cl Release and installs verified
application-local Mesa. Match the artifact's GitHub run ID, attempt and
SHA to a successful job and the same values in `request.txt`. A complete
artifact contains `complete.txt`, elapsed milliseconds for each scan in
`scans.txt`, and the total driver seconds in `duration.txt`. Use the job
duration to measure runner cost including setup and build.

Before considering promotion, require 20 consecutive complete first attempts
on isolated Windows clang-cl Release runners. Investigate every failure,
retain the original evidence and restart the sequence after corrections.
Track this separately from UIA reliability and PR selection comparisons.
Estimate up to 15 runner minutes per trial from the timeout, plus setup and
build. Measure actual hosted cost before promotion. Hosted execution,
hosted controlled failure evidence and promotion remain open. Keep repeating the
10 showcase and 16 demo scans until equivalent coverage is proven. Real
assistive-tool trials, including Narrator speech and usability, remain required.
