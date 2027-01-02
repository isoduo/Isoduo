# Acceptance coverage

Use this map for [#163](https://github.com/isoduo/Isoduo/issues/163) to decide
which parts of a case still need a run. It describes the inventory at
[`37e0f73`](https://github.com/isoduo/Isoduo/tree/37e0f7363ae9534145d0ee6b9d062387b2a45aed).
It changes no checks, release gates or private instructions. Recheck selection
at the tested revision as [#146](https://github.com/isoduo/Isoduo/issues/146)
changes the workflows.

## How to credit an assertion

1. Start with the required rows below. Expand each appearance, backend, build,
   state and iteration separately. Compare the expected set with the configured
   inventory (`ctest --show-only=json-v1`), then with what the job actually ran.
   A registration, successful build or green job alone cannot establish execution.
2. Require the full tested commit SHA, workflow run and attempt, job link,
   platform, compiler, build type and applicable row dimensions. Match each
   named test or driver to a successful exit and its case output in the log or
   artifact. Check observed values against the stated expectation. For a
   grouped test, require all applicable subcases, including any silent checks
   enforced by its exit status. Inspect internal skips too.
3. Keep the affected step **open** for missing, skipped, cancelled, incomplete,
   wrong-configuration or stale evidence. Record unavailable prerequisites
   separately from a failed assertion. Preserve first failures across retries.
   Record the missing row and reason even if other rows passed.
4. The retirement column names only the duplicate work that matching evidence
   could replace. Keep current safeguards until equivalent checks are proven
   reliable and adopted. Trial environment-sensitive checks in isolation against
   a stated reliability criterion before promotion. Keep required local records
   and sign-offs. Where only a fixture exists, retiring its repeat saves no
   physical step.

The current workflows do not reconcile this entire inventory. An automated
evidence check still needs to compare expected and observed keys, reject
duplicates and report gaps by SHA and configuration. Test it with a missing
case, a skipped prerequisite, a partial scan set and a stale iteration.
Until then, retain the private completeness checks and investigate omissions.

### What ordinary CI selects

Read the [CTest registrations](../CMakeLists.txt) and
[Linux registrations](../cmake/LinuxDesktop.cmake) alongside the workflows.

| Workflow | Selection |
| --- | --- |
| [Core](../.github/workflows/core.yml) | Windows clang-cl Debug and Release core, MSVC Release core. Shared behavior also runs in Linux Release core with Clang and GCC. Core has no native desktop. |
| [Linux](../.github/workflows/linux.yml) | Both compilers build the Release desktop. The [desktop presets](../cmake/LinuxPresets.json) stop after build. Explicit desktop steps run the case inventories, the display-independent checks, static checks, `linux_x11_events`, `wayland_window`, `linux_x11_clipboard_events`, `wayland_clipboard_events`, `linux_x11_clipboard_repaint` and `wayland_clipboard_repaint`. A [separate driver](../cmake/ci/TestLinuxRendererFaultSweep.cmake) runs the X11 fault sweep under Xvfb for OpenGL and Vulkan. Advisory steps trial window closure, clipboard transfer, AT-SPI, renderer sessions and focus, layout and shutdown. |
| [Render](../.github/workflows/render.yml) | Windows clang-cl Release runs the full desktop suite with Mesa llvmpipe and lavapipe, including `uia_*`. It handles naming and no-driver tests separately. Debug selects diagnostics, renderer failure, the OpenGL sweep and Vulkan validation tests. A Release result cannot fill a Debug row. |
| [UIA trial](../.github/workflows/uia.yml) | Optional Windows clang-cl Release `^uia_` selection overlaps Render. Track its first attempts separately. Neither this filter nor Render invokes Axe.Windows. |

## Worked examples

These are hypothetical decisions for one requested SHA. Assume matching
Release builds and complete first-attempt results unless the row says otherwise.

| Decision | Evidence supplied | What it settles |
| --- | --- | --- |
| Covered | Render reports UA03 passing in both `uia_demo_web` and `uia_demo_material` with successful client and host exits. | Credit the disabled Save state and `Ctrl+S` metadata for both appearances. No second client invocation is needed to prove that assertion. |
| Partly covered | Both `uia_ime_simulation_*` tests pass UIA21. | Credit the simulated rejection and unchanged value. Leave the real Bopomofo preedit run open. |
| Unsupported | `vertical_text` returns 77 for a missing JhengHei weight while `vertical` passes. | Credit the core geometry only. Keep the font-dependent pixels open until a run with all weights passes. |
| Missing | Clang passes `linux_fonts`. GCC only lists it. | The GCC fixture result stays open. |
| Incomplete | 25 of 26 Axe states have artifacts. The last log shows no errors but has no state confirmation. | The last scan and the combined requirement stay open. |
| Wrong configuration | All 40 GC01 comparisons pass on llvmpipe. | Credit that software renderer. The hardware run stays open. |
| Stale | Both stress suites passed on the previous SHA. | The new candidate's stress rows stay open even if the release version is unchanged. |

## Linux without a display

At the inventory revision the desktop jobs omitted the first nine checks in the
table below. The
[display-independent runner](../cmake/ci/TestLinuxDisplayIndependent.cmake)
now uses the existing Clang and GCC Release desktop builds. After building,
run `cmake -DPRESET=linux-clang-release -P cmake/ci/TestLinuxDisplayIndependent.cmake`
and repeat with `linux-gcc-release`. It checks the configured inventory, clears
display and session connections, isolates settings and temp files, and requires
one distinct JUnit pass per compiler for each name, across 13 test groups, in
the [reviewed case list](../cmake/ci/LinuxDisplayIndependentCases.cmake).
The registered font fixture still supplies the test catalog.

These ordinary checks run during full execution, including PR comparisons
and conservative fallback. Match each named result to the request and preset.
Budget two extra CTest invocations per desktop job (inventory and execution)
and one negative fixture suite per Linux core job. No extra build or runner
is scheduled. [Hosted runner cost](#hosted-runner-cost) names the steps that
show this cost. Keep all repeats open pending matching evidence and review.

| Check | Expected fixture result | Repeat eligible for retirement | Remaining work |
| --- | --- | --- | --- |
| `linux_fonts` | Known family resolves, mixed scripts use fallback, real faces beat synthesis and a missing character is reported once. | Replaying the font fixture | Run installed and per-user font discovery, face selection and missing-glyph diagnostics in both native sessions. |
| `linux_preferences` | Off wins over reduced motion. A failed read retains the setting and removal restores the default. | Replaying preference values and errors | Change and restore the live session preference and observe the running app. |
| `linux_desktop_startup` | Unreachable displays produce a window failure with the expected backend and no desktop. | Repeating unavailable-display startup | Confirm the native window and backend on successful launch below. |
| `linux_keys` | Known symbols, letters and modifiers map correctly and Alt chords are filtered. | Rechecking the key table | Exercise real shortcuts and composition in each session. |
| `x11_ime` | XIM edits and caret offsets follow the owning field. A new field gets a fresh context. | Replaying XIM callbacks and spot requests | Run the X11 IME trial below. |
| `wayland_ime` | Batched edits apply to their owner and late commits cannot edit the new field. | Replaying text-input events | Run the Wayland IME trial below. |
| `linux_render_verify_args` | Recovery defaults to OpenGL and accepts Vulkan without treating the flag as a folder. | Rechecking argument parsing | Run actual recovery for each renderer. |
| `linux_demo_perf_report` | Synthetic samples split warmup from steady state. A 20 ms delay fails the normal budget and passes the self-check. Unknown timing stays unknown. | Recalculating sample reports | Measure real startup, load and idle below. |
| `settings_startup_linux` | XDG, home fallback and override select the right directory. Bad settings survive quarantine. Invalid options fail with the expected diagnostic. | Repeating headless startup failures | Check the real session's save and reopen path under D23. |
| `host_session` | A fake window drives arrangement, focus, scrolling, IME editing, timers and renderer failure through one session. | Replaying the same scripted session calls | Keep the native window, input method and renderer checks below. |
| `host_session_frame` | Frame requests share a time sample, pause while hidden and discard unfinished work on stop or renderer rebuild. | Replaying the scripted frame sequence | Observe pacing, hide and restore under each compositor. |
| `host_session_pointer` | Scripted presses, drags, popups and menus act on the frame the user saw, including close and cancel during an event. | Replaying the scripted pointer sequence | Exercise real pointer input on each desktop. |
| `host_session_scrolling` | Scripted wheels, thumbs and focus moves scroll the page, lists, dropdowns, menus and dialogs, and clipped drawing requests wait. | Replaying the scripted scroll sequence | Exercise real wheel and touchpad scrolling on each desktop. |

### Frame preparation scenarios

This maps the twelve scenarios in
[#198](https://github.com/isoduo/Isoduo/issues/198) to their checks for
[#208](https://github.com/isoduo/Isoduo/issues/208). The shared cases use a
fake window and a controlled clock and are part of the desktop builds. Names
without a suite are in `host_session_frame`. The native checks need a desktop.
Windows names have an `_opengl` and a `_vulkan` registration. Linux names are
probes of the [renderer session trial](linux-renderer-session.md), except
`drawing_frames` and `renderer_fault_sweep`, which are CTest registrations.
A dash means that the scenario has no native check of its own there.

| Scenario | Shared cases | Windows | Linux |
| --- | --- | --- | --- |
| 1. Delayed paint | `delayed_paint_uses_current_layout_and_original_time` | `drawing_delayed_paint`, `drawing_paint_first` | `frame-handoff` |
| 2. Redraw and continuation | `redraw_and_continuation_are_independent` (single pass), `deferred_paint_keeps_redraw_and_continuation` (split) | `drawing_overdue_continuation` | `frame-handoff` |
| 3. Cancellation in the gap | `delayed_paint_uses_current_layout_and_original_time`, `canceling_during_pause_keeps_redraw` | `drawing_canceled_continuation` | — |
| 4. Overdue continuation | `deferred_paint_keeps_redraw_and_continuation` | `drawing_overdue_continuation` | — |
| 5. Hide and restore | `hidden_window_resumes_with_fresh_time`, `minimized_window_resumes_with_current_geometry`, `occluded_window_resumes_with_fresh_time` | `drawing_restore_from_hide`, `drawing_restore_from_minimize`, `drawing_restore_from_occlusion` | `drawing_frames`, `pause-during-frame-layout` |
| 6. Renderer failure and rebuild | `renderer_rebuild_discards_unfinished_time`, `renderer_recovery_waits_for_visibility` | `drawing_area_recovery` | `drawing_frames`, `renderer_fault_sweep` |
| 7. Nested event loop | `nested_paint_leaves_one_handoff` | `drawing_nested_paint` | — |
| 8. Invalidation during relayout | `callback_layout_pass_yields_with_an_invalidation`, `source_read_retires_a_component_from_the_frame` and, in `HostSessionScrolling`, `clippingDefersARequest`, `cancelingAClippedRequestPreventsDispatch`, `removingAClippedAreaPreventsDispatch` | — | `drawing_frames`, `layout-retained` |
| 9. UI environment stop | `stop_during_initial_layout_skips_dispatch`, `thrown_callback_skips_later_callbacks_and_layout`, `stop_discards_an_unfinished_frame_and_requests` | `drawing_timer_frame_stop`, `drawing_paint_frame_stop`, `desktop_stop_admission` | `frame-stop` |
| 10. Independent environments | `delayed_paint_uses_current_layout_and_original_time`, `nested_paint_leaves_one_handoff`, `stopped_frame_leaves_independent_session_running` | `drawing_independent_frames` | — |
| 11. Callback-only frames | `callbacks_can_continue_without_drawing` | `drawing_frames` | `drawing_frames` |
| 12. Idle | `last_transition_hands_off_its_endpoint`, `callbacks_can_continue_without_drawing` | `drawing_frames`, `desktop_timers` | `drawing_frames`, `frame-handoff` |

[Compile probes](../tests/frame_ownership.cmake) run while CMake configures a
build with tests. They fail if a native host can apply a frame time, advance
the clock or dispatch callbacks itself.

## Linux desktop integration

Use isolated native X11 and Wayland sessions with Release desktop builds.
Record the actual protocol, service and renderer for each applicable Clang
and GCC build. For rendering rows expand both OpenGL and Vulkan where
supported. Verify Xfce/Xorg and GNOME Wayland separately. XWayland cannot
stand in for native Wayland. The X11 event tests use a private Xvfb server.
The Wayland event tests use a fixture compositor. Neither covers real
desktop services. The rows below need additional execution unless a specific
CI step is identified.

| Existing check and gap | Expected result and evidence | Repeat eligible for retirement | Remaining real-platform run or trial |
| --- | --- | --- | --- |
| Event fixtures above and [native driver](../tests/linux_desktop_native.cpp) `close`, `program`, `wrapper` in the [virtual desktop trial](linux-window-lifecycle.md) | Log window identity and callback order. Web vetoes the first close, accepts a button activation, then exits on the second request or an explicit close inside that callback. Material's wrapper accepts input and exits on close. | Repeating each proven close sequence | Drive those window-manager requests on each real desktop until covered, including window release and exit status. |
| [Virtual desktop focus, layout and shutdown](linux-focus-layout.md) | Exercise the existing native desktop scenarios with explicit X11 and Wayland, OpenGL and Vulkan. Verify the focused button's placement, retained or blank layout and recovery, and shutdown after injected failures. | Repeating these same scenarios after equivalent coverage is proven | Keep physical input, compositor behavior and real driver recovery verification. |
| Clipboard event and repaint tests selected above | Require each protocol to deliver the transfer result without more input. Require each to present a text and an error that the application posts. A failed paste emits one diagnostic and an idle window stops painting. | Repeating the fixture delivery and repaint tests | Check transfer between independent processes and verify the actual desktop service below. |
| `richtext` covers delayed completion and stale edits. [Native clipboard peers](../tests/linux_clipboard_native.cpp) run as two processes per case in isolated X11 and Wayland sessions. | Compare the complete plain and styled payloads, the exact bold teal span on the first four characters, text-only paste and a large payload with a known suffix. A deliberately shortened source must fail the target's equality check. Each session has a 30-second cap and releases ownership when the source exits. | Repeating the same virtual peer transfers after stability is established. Keep first-attempt logs and require all ten registrations to complete on each compiler before assessing stability or runner cost. | Check both directions with an external editor and the real clipboard service, including clipboard manager behavior after owner exit. |
| Registered `desktop_atspi_*` failure and lifetime tests depend on D-Bus. The isolated `linux_atspi` suite uses the real registry and a separate client process. | Discover the field and invoke the fixture over AT-SPI. Check ordered queued text edits, menu showing states, and rejection of stale editable objects on X11 and Wayland. A replacement receives one insertion at offset 3, yielding `New!`. Missing events and unavailable services have separate cases. | Repeating the queued text, menu and replacement sequences is a candidate for retirement after matching hosted evidence and owner review. | Keep external assistive-tool integration, roles, bounds, coordinates and real desktop service checks open. See [isolated AT-SPI verification](linux-atspi.md). |
| Registered `drawing_frames_*` | Frame trace shows ordered times, no extra submissions for callback-only work, pause when clipped, resume after reveal or rebuild and idle after the final request. | Repeating the scripted frame sequence | Count actual submissions and observe hide, restore and pacing under each compositor. |
| Registered `desktop_focus_reveal_*`, `desktop_layout_retained_*`, `desktop_layout_initially_invalid_*` | Frame bounds reveal the focused item. Invalid layout reports a diagnostic and retains surviving content or shows a blank initial page. | Repeating those focus and layout transitions | Resize and change output scale. Compare measured bounds, caret hits, scrolling and dropdown selection with real input. |
| Registered `desktop_ui_stop_*`, `desktop_event_dispatch_error_*`, `desktop_application_exception_*`, `desktop_renderer_internal_*` and teardown tests | For page, post, close and renderer exceptions require the original stop cause even after a second fault. Check diagnostic before closure and the prescribed teardown exit in the [failure tests](../README.md#presentation-verification). | Reinjecting the same faults on a matched backend | Run the native exception suites on uncovered sessions and drivers. Verify the real failure prompt and retry or cancel through the desktop helper. |
| `renderer_fault_sweep_*` and native `faults` | The Linux desktop jobs run the X11 software sweep as a check. The advisory [renderer session trial](linux-renderer-session.md) repeats the sweep on X11 and Wayland with OpenGL and Vulkan. Require per-fault startup, paint, read-only failure and explicit rebuild outcomes. Return 77 supplies no coverage. | Repeating the same injected sweep on the same stack | Run both session sweeps until the trial is stable, plus the OpenGL faults probe and the recovery prompt. Retain hardware recovery and Debug Vulkan validation where required. |
| [Linux renderer session trial](linux-renderer-session.md) | Clang and GCC Release each trial 26 isolated combinations of protocol, renderer and probe. Check backend identity, frame delivery and callback-only pacing, retained layout, and recovery after injected submission and acquisition faults. | Pending trial evidence for the same software-rendered step | Verify visible pixels, compositor timing and actual driver recovery on the physical Linux setups. |
| IME fixtures above and native text geometry probe | Log value, selection and focus for single-line, multiline and styled fields. Commit once to the owner, preserve committed text on cancellation and save and reopen the result. | Replaying an equivalent scripted edit sequence | Run N17 and D23 with all five input methods on each specified desktop. Check actual candidate placement at the caret, Escape and focus changes. |

Before promoting the clipboard transfer trial, require 20 consecutive distinct
eligible hosted revisions with complete first attempts in both compiler
configurations, with all ten cases passed and no retries, skips, timeouts or
failures. A revision is unavailable when the tool installation or the trial
step is skipped or cancelled, the JUnit artifact is missing or lacks a case, a
case exits 77, or its isolated session does not start. An unavailable revision
supplies no evidence and restarts the count, as a failure does. Investigate the
setup diagnostic before starting another series.

## Windows and accessibility

Use Windows clang-cl Release for desktop cases, **Web and Material** for
appearance-dependent cases. Isolate profiles, foreground input and clipboard
use. The [demo client](../tests/uia_demo_client.cpp) runs in
`uia_demo_web` and `uia_demo_material`. Require each named case line and
successful client and host completion. The following repeats are the UIA
portions of the demo run only. Preserve the required local record and separate
Axe and author trials.

| Case | Independent expectation and evidence | Repeat eligible for retirement | Limit |
| --- | --- | --- | --- |
| UA01 | Navigation is a required single-selection list. Selecting Items produces selection and structure events. | Replaying page selection and listening for both events | Narrator navigation remains a trial. |
| UA02 | The hidden name disappears from search. Its cached value remains readable and rejects writes. | Rechecking the hidden element through UIA | No visual or speech claim. |
| UA03 | Clean Save exposes `Ctrl+S` and is disabled. | Reading shortcut and enabled metadata | Real shortcut delivery belongs to KW02. |
| UA04 | Both item and close dialogs expose modal Window patterns. Close cancels each. Require both lines. | Repeating both dialog pattern checks | Physical close routes belong to CR05. |
| UA05 | Closing a dirty window raises WindowOpened. Discard exits zero without calling save. | Repeating the fixture discard sequence | The save guard cannot prove default-path persistence. |
| UA06 | Editing prefixes the original window name with one asterisk. | Rereading the title before and after editing | No visual title-bar claim. |
| UA07 | Expanding the fixture's font list exposes 151 children. The last is offscreen. | Recounting UIA options and checking visibility | The 150-family fixture cannot verify installed fonts. |

The [full client](../tests/uia_client.cpp) runs as `uia_web` and
`uia_material`. UIA18 runs inside each invocation. A separate
`--uia18` run would duplicate that assertion. Keep ordinary checks separate
from release stress. Render selects the CTests in this section. The private
real-input runs and scans still need isolated desktop automation.

| Existing check and gap | Expected result and evidence | Repeat eligible for retirement | Remaining run or trial |
| --- | --- | --- | --- |
| UIA18 in the full client | Require both lifecycle flags. Handled failure keeps reads, denies Apply without mutation and allows it after rebuild. Unhandled failure exits 12 and invalidates cached elements. | Repeating both injected UIA failure paths | Keep actual driver recovery below. |
| UIA21 in `uia_ime_simulation_*`. `host_session_ime_recovery` checks targeting separately. | With simulated preedit, Value exposes only committed text, SetValue fails and composition survives. | Repeating simulated composition | Run the cross-process UIA probe with real Microsoft Bopomofo preedit. |
| `demo_keyboard`, `settings_close_host` and `host_native` | Check that undo and redo restore the expected volume, save clears the dirty marker and reopening restores the edited item. A close callback must see composition settled. | Repeating the simulated keyboard and close sequences | KW02 needs all 12 real input steps. CR09-real needs the committed draft before the close callback. E01 needs real commit, cancel, selection, focus and undo checks. |
| `demo_settings_smoke` uses a settings directory override. `demo_settings_default_profile` is an opt-in trial for APPDATA. | For Web and Material, save the exact edited name to `AppData/Roaming/Isoduo/SettingsDemo/settings.json` in a clean disposable Windows profile, close normally and verify the value in a fresh process. | Repeating this rename, Save, close and reopen sequence at the default path after matching hosted evidence and owner approval. | Run the isolated hosted trial described below. Keep the existing APPDATA step pending trial evidence. |
| `settings_close_host` and UA04–UA05 | A dirty window prompts and Cancel keeps it open. Record the result for each entry point. | Repeating injected close handling | CR05 needs the title-bar X, Alt+F4 and taskbar Close in a real shell until each is covered. |
| `context_menu`, `host_native` and demo UA12 | Field and Items menus expose the expected labels, focus and commands. Disabled actions refuse invocation and dismissal removes the menu. | Repeating menu state, invocation and event checks | Try both menus with mouse, keyboard and Narrator for actual speech and usability. |
| `pointer_routing`, `host_session_pointer` and `host_session_scrolling` | The fixture places the caret at offset 6 on line three. Dragging moves the page offset to 300. A dialog blocks the page thumb but allows its own scrollbar. | Repeating synthetic clicks, drags and overlap | Run RI01 to place a marker on line two, RI03 for steady travel to the end and RI04 for a blocked page drag at 660 px. The demo margin prevents true overlap. Only the routing fixture forces it. |
| `multiline` and host composition tests | Enter stays with the IME during composition. Wrapping alone must add no newline. | Repeating the separate synthetic Enter and wrap checks | RI02 needs a real wrapped Bopomofo commit and a value comparison. |
| AXE01, private showcase scans | Verify `v01`, `region`, `v02`, `v03`, `dialog` for each appearance. | Repeating those 10 scans once proven | Run the isolated showcase scans until covered. |
| AX01, private demo scans | Verify `general`, `items`, `appearance`, `about`, `items-dialog`, `delete-dialog`, `close-dialog`, `font-open` for each appearance. | Repeating those 16 scans once proven | Run the isolated demo scans until covered. |

The **Windows pointer trial** runs for pull requests, pushes to `main` and tags, and
manual dispatch. It configures Windows clang-cl Release with
`ISODUO_BUILD_POINTER_TRIAL=ON`. Its dedicated runner executes all six combinations of
Web and Material with RI01, RI03 and RI04. RI01 checks the complete note after inserting
`#` after “second”. RI03 samples four equally spaced drag positions from the bottom
and checks that the offset decreases at every step and ends at the original top.
RI04 opens the note color dropdown at a 660-pixel outer window width, dismisses the
dropdown, and checks that the dialog blocks movement of the page thumb.

Use 20 consecutive complete first-attempt runs of all six cases as the stability criterion
before considering promotion. Retain the CTest results by SHA and configuration, read
runner cost as [described below](#hosted-runner-cost), and investigate every unavailable result or failure before
starting another consecutive series. Foreground loss or input refusal is reported as
unavailable, and an incomplete run cannot count toward stability. Ordinary PR, full and
fallback verification still use the existing deterministic checks. The workflow selects the
trial on every pull request without the verification planner. The
`validate_pointer_trial_inventory` CTest in the core jobs is its controlled failure: it
rejects missing, duplicate, skipped, failed and errored results. It does not break the
product. Stability stays open until the 20 runs exist. Keep the overlap fixture, the existing author
checks, the real Bopomofo session and physical multi-monitor verification.
For Axe.Windows require **26 distinct scans** with the expected state before
and after each scan, the scanner version, exit status, findings, exclusion
record and matching scan artifact and log. Expect zero errors and no excluded
rules. A duplicate cannot fill a missing state. A successful UIA client does
not establish any scan result.

### Default settings profile trial

Use a fresh GitHub-hosted Windows VM dedicated to the trial, with an interactive desktop and a disposable runner profile. Set `ISODUO_DISPOSABLE_WINDOWS_PROFILE` from the verified VM allocation for the trial step. Use the absolute native profile path and leave the Windows folder configuration intact. The driver checks that the profile and its conventional Roaming directory match Windows' known folders, that the path has no reparse points and that the Isoduo directory is absent. CTest reports unavailable isolation as skipped. The job must dispose of the VM even after cancellation or timeout.

The advisory Windows default settings workflow runs on PRs, pushes to main and tags, and manual dispatch. PR runs include forced-full and conservative-fallback cases because the trial does not depend on planner selection. The workflow configures `windows-clang-cl-release` with `-DISODUO_TRIAL_WINDOWS_DEFAULT_SETTINGS=ON` and builds the two settings demos and `isoduo_demo_settings_smoke`. It runs only `demo_settings_default_profile` and uploads JUnit and a result tagged with the tested SHA, preset, run ID, attempt, outcome and elapsed time. Attempt 1 provides the stability evidence. The test owns its newly created Isoduo directory, starts two processes per appearance and cleans up after each appearance. The test budget is 120 seconds per run, with build and runner provisioning measured separately.

Before promotion, require 20 consecutive first-attempt passes on fresh hosted profiles for the intended preset. Record controlled failures separately for a wrong save location, a failed save and an incorrect reload. Investigate any unexpected failure before restarting the stability count. Check placement for changes affecting Windows settings, full verification and conservative fallback with the verification planner and verdict. Require evidence for the current revision and configuration and reject missing, skipped, cancelled or stale results before allowing a required result to pass. This opt-in preparation leaves the current verification inventory and APPDATA checklist in force.

### Windows demo interaction trial (#172)

Use a fresh Windows clang-cl Release build on an isolated interactive desktop.
Keep these opt-in cases separate from the UIA reliability trial and ordinary
verification. Each case launches its own demo host with in-memory settings.
The host fails on any save. No case sends global input. Only `taskbar_close`
operates Explorer, and only the demo's own taskbar button and its menu.

```powershell
cmake --preset windows-clang-cl-release -DISODUO_TEST_DEMO_INTERACTIONS=ON
cmake --build --preset windows-clang-cl-release --target isoduo_uia_demo_client isoduo_uia_demo_host
ctest --preset windows-clang-cl-release -L '^demo-interaction-trial$' --no-tests=error --output-on-failure --output-junit demo-interactions.xml
```

Require these eight `demo_trial_<route>_<appearance>` results in each of
`web` and `material`. Keep the matched UA01–UA07, UA12 and UIA18 results
above. Reuse `settings_close_host` for file bytes and reopen behavior.

| Routes | Repeat covered by a matching result |
| --- | --- |
| `title_bar`, `alt_f4`, `system_close` | Invoke the title-bar Close button through Windows accessibility, deliver the Alt+F4 system key message or deliver the Close system command. Each must show “Save changes?” twice. Cancel keeps the edited checkbox value. Don't Save exits zero without saving. |
| `taskbar_close` | Give the demo process its own AppUserModelID, find the one button with that ID under `Shell_TrayWnd`, open its context menu through UI Automation and invoke the shell's "Close window" entry. The client sends no close message. The prompt, Cancel and Don't Save results must match the three routes above. |
| `field_pointer`, `field_keyboard` | Open Search by right-button messages or the Menu key. Check disabled Copy and enabled Select All with English labels and shortcuts. Invoke Select All, read back exactly `sample` as the selection and verify focus returns to Search. |
| `row_pointer`, `row_keyboard` | Right-click T003 after selecting T001, or use the Menu key on T002. Check enabled Edit and Delete with English labels and shortcuts. Edit must open Template 03 or Template 02 respectively. Cancel returns focus to the list. |

Record the SHA, configuration, all 16 first-attempt outcomes and elapsed
runner minutes including setup. Exit 77 reports an unavailable capability.
Missing, skipped, failed, cancelled or stale cases earn no credit. Require
20 consecutive complete first-attempt hosted passes before considering
promotion. Investigate each failure and retain the first result. Read hosted
cost as [described below](#hosted-runner-cost). Stability is pending. No
checklist step changes yet.

An unavailable `taskbar_close` result means that the route did not run: there
is no Explorer taskbar, the demo's button cannot be identified without doubt,
or the taskbar offers no context menu with an invocable "Close window" entry
(the English shell name). The printed reason says which. It is neither a
product pass nor a product failure, and the inventory rejects the run as
incomplete. A shell command that is invoked but does not open the save prompt
is a failure.

Keep CR05 for physical input in an isolated shell, including taskbar Close by
mouse. The system command alone cannot establish Explorer delivery; only a
passing `taskbar_close` result does. Keep CR09-real
for actual IME composition and Narrator trials for speech and usability.

## Presentation and diagnostics

Use both appearances for visual matrices. Windows desktop rows use Render
Release unless otherwise stated. Expand renderer pairs to OpenGL and Vulkan.
The [MX01 matrix](../tests/presentation_matrix.hpp) crosses light and dark,
standard and compact, text sizes 12, 16 and 28, 960×720 and 640×480 DIP,
and scales 100% and 150%. For the [image comparison](../src/render.cpp),
a channel difference above 8 marks the pixel different. Require at most
0.5% different pixels overall and passing role and region checks. Preserve
the matrix keys, comparison results and difference images on failure.

| Existing check and gap | Independent expectation and evidence | Repeat eligible for retirement | Remaining run or author trial |
| --- | --- | --- | --- |
| MX01 in `edit_form` and `presentation_matrix_native` with its `_vulkan` variant | Fake measurement and shaped text must each place and reveal focusable components at the specified DIP sizes and scales. Shaped frames must also match the CPU reference. | Rechecking the same geometry and software pixels | Run real scale changes and assess legibility. |
| GC01 `render_compare` and `render_compare_vulkan` | Verify the actual renderer and compare 40 showcase rows per backend against the CPU reference across 10 scenarios, both appearances and scales 100% and 150%. | Repeating the software showcase matrix | Run the hardware matrix and retain the device results separately. |
| VC01 `demo_render_compare` and `demo_render_compare_vulkan` | Verify the actual renderer and require 72 demo rows per backend in `demo-render-compare.tsv`. Compare nine scenarios (`SD-a` through `SD-i`) against the CPU reference for both appearances, light and dark, and scales 100% and 150%. All 8 `SD-i` rows must also show ink and matching pixels in the [vertical label](../tests/render_role_checks.hpp) on the About page. | Repeating the software demo matrix | Run the full matrix on hardware. If an older verifier expects a 64-row matrix, keep hardware evidence open until all 72 rows per backend are verified. |
| Separate [drawing checks](../tests/host_verify.cpp) in both demo comparison tests | Require 12 `showcase-` log entries per backend across both appearances, light and dark, and scales 100%, 125% and 150%. Each checks the chart and paused indicator for full visibility, accent color and matching pixels. Failures affect the exit status. These checks add no demo TSV rows. | Repeating the same software drawing checks | Retain the drawing results from each hardware run separately. |
| `vertical`, `vertical_text`, `host_native` VT05 and demo UA13 | Require column geometry, glyph pixels for three JhengHei weights, CPU/OpenGL agreement and the reading-order UIA name and box. Missing weights cause a skip (77). | Rechecking each proven geometry, pixel or UIA assertion | Supply missing fonts and rerun. Review About in light and dark for punctuation, clockwise Latin, paired digits, right-to-left columns, reflow and scrolling at different scales. |
| PR01 in the private host presentation run and ordinary simulated composition | Check position requests against the new caret during size, family, theme and density changes. Require one commit and one undo entry. | Replaying synthetic position calculations | Run real Bopomofo with JhengHei and MingLiU and visually confirm the candidate window. A request cannot prove its on-screen location. |
| D01, GA05, PR02 and UIA17 | Forced scale and UIA resize cover geometry only. Require actual DPI events, selection, caret and hit alignment, popup placement, one atlas clear on the 100% to 150% move and UIA field and glyph bounds with layout events. | Repeating forced geometry and resize comparisons | Run 100% to 150% and back, PR02 at size 28 from 150% to 100% and back, and the UIA 144 to 120 DPI round trip with layout notifications. Check actual DPI values because the client accepts any two distinct scales. Inspect candidate placement and text clarity. |
| PR03 in the [host verifier](../tests/host_verify.cpp) and [disposable profile trial](../tests/pr03/trial.cmake) | Require the pinned Ubuntu file in the DirectWrite system set after user registration, a catalog entry and the same requested and primary family. Missing or unsupported registration leaves a gap. | Repeating discovery on an equivalent supported profile after promotion | Run registration and resolution on uncovered profiles and confirm the selected font renders correctly in the demo. |
| PR04, host verifier `--trial-screenshots` and [gallery trial](../tests/pr04/README.md) | Match 16 distinct V01 bitmaps to the manifest across both appearances, light and dark, standard and compact, sizes 16 and 28. Report font-switch time separately with unavailable fonts identified. | Regenerating an equivalent image set after promotion | Retain the author's image review, demo font-switch trial and explicit sign-off. Timing has no pass threshold. |
| `animation`, `drawing_area`, `host_native`, `drawing_frames_*`, `drawing_area_pixels_*` | Controlled times produce expected intermediate and final values. Reduced or disabled motion ends framework transitions immediately. Compare drawing pixels and pause and resume counts. | Replaying controlled timelines and software comparisons | Run DM01–DM02 on Windows and DM03–DM04 on both Linux desktops with live preferences and both renderers. Check indicator stop, pause, resume, 300 ms transitions and direct jumps with motion off. Restore settings. Review light and dark appearance. |
| Visibility probes and DM05 | A hidden callback is different from a covered window. Require effective cover and uncover, then a visible change within the recovery budget (267 ms by default) for each valid run. | Repeating the scripted visibility probe | Measure real occlusion recovery, indicator rate and CPU at the target display scales. A blocked cover attempt leaves a gap. |
| `renderer_failure`, `renderer_failure_vulkan`, `renderer_fault_sweep_*`, `drawing_area_recovery_*` and PS10 `presentation_recovery` | Require read-only failure, no drawing while failed and explicit recovery. PS10 compares the first rebuilt frame with independently configured presentation settings. | Reinjecting the same software faults and repeating PS10 | Run hardware sweeps. Keep RF06 showcase and TD01 demo driver-reset trials with retry, diagnostics and before and after images. |
| DG03 `diagnostic_queue` tests the sink. `diagnostics` runs alongside it. | With no receiver the test sink gets one Debug line and zero Release lines. Require a separate captured message for the real Windows output channel. | Repeating the sink test in matching builds | Capture actual Debug `OutputDebugStringW` output. Keep debugger inspection until equivalent capture is proven. |
| RD01 and DG05 | Diagnostic checks cannot verify a graphics debugger's view. Require Debug showcase and demo captures with component groups including `app.nav` and `general.name`. | None from ordinary diagnostics | Inspect graphics captures in RenderDoc. Record tool unavailability as a gap. |
| PM01-PM05 and PF01-PF05, `perf_instrumentation` and report fixtures | Check startup, list and typing samples, warmup separation, ten-second idle with no paints or presents, CPU budget and detection of the injected 20 ms delay. | Rechecking deterministic calculations and delay detection where proven | Measure showcase and demo on idle hardware at the specified 1080p and 4K workloads. Label offscreen measurements separately. Smoke runs omit acceptance timing. |
| UT01 | Require a completed trial record for each appearance. | None | The author judges appearance, interaction and usability. |

### DG03 Windows diagnostic output trial

In an x64 Visual Studio developer environment, configure separate build
directories with the `windows-clang-cl-debug` and `windows-clang-cl-release`
presets and `-DISODUO_TEST_WINDOWS_DIAGNOSTIC_OUTPUT=ON`. Build
`isoduo_windows_diagnostic_output`, `isoduo_diagnostic_queue_tests` and
`isoduo_diagnostics_tests` in each directory. Run the following with the
matching configuration and build directory.

```text
ctest --test-dir <build-dir> -C <Debug-or-Release> --no-tests=error --output-on-failure -V -R "^(windows_diagnostic_(output|observer)$|(diagnostic_queue|diagnostics)[.])"
```

The capture checks require one matching Unicode diagnostic in Debug and zero
in Release, with a working observer confirmed in both. The observer checks
inject missing and duplicate Debug records, a Release leak and a missing
handshake. Record first-attempt results and elapsed time for both configurations
against the tested revision. Keep real device resets and RenderDoc inspection
as separate trials. The `documented_diagnostic_selection` CTest fails when a
documented group matches no registered test.

Render runs the two capture checks in its Debug and Release jobs as the advisory
trial `windows_diagnostic_trial`. The required test selection leaves them out.
PR verification lists the trial once per configuration, and each run, including
`main` and tag pushes, uploads
`windows-diagnostic-trial-<preset>-<sha>-<run>-<attempt>` with the JUnit result.
Before promotion require 20 consecutive distinct eligible revisions on which
both checks pass on the first attempt in both configurations. Investigate a
failure or an unavailable observer and restart the count. The two Render
`Trial the Windows diagnostic output (DG03)` steps supply the hosted results.
`windows_diagnostic_observer` in the same steps is the controlled failure.
[Hosted runner cost](#hosted-runner-cost) names what to read. The stability
count stays open.

## Hosted runner cost

This map records no measured values. For the tested SHA, open the named job and
read the duration of each listed step, or the time CTest prints for a named test
in that step's log. Record the value on the ticket with the run and attempt.
Where a build is shared with other checks, its duration is not all incremental
cost.

| Ticket and check | Hosted job and steps | What the cost consists of |
| --- | --- | --- |
| [#165](https://github.com/isoduo/Isoduo/issues/165) display-independent checks | Linux desktop clang and gcc: `Run desktop checks without a display`. Linux clang: `Run remaining Clang core checks`. Linux gcc: `Run GCC core tests and project checks`. | Two CTest invocations on each shared desktop build, and the `linux_display_independent` fixture in each core job. |
| [#166](https://github.com/isoduo/Isoduo/issues/166) window closure trial | Linux desktop clang and gcc: `Install virtual desktop trial tools`, `Build desktop`, `Trial native X11 and Wayland window closure`. | Tool installation shared with #167 to #170, two test executables in the shared build and eight isolated cases. |
| [#167](https://github.com/isoduo/Isoduo/issues/167) clipboard transfer trial | Linux desktop clang and gcc: `Check Linux clipboard trial build validation`, `Collect isolated native clipboard evidence` and the artifact upload after it. | Two peer executables in the shared build, one validation fixture, ten isolated cases and the upload. |
| [#168](https://github.com/isoduo/Isoduo/issues/168) AT-SPI trial | Linux desktop clang and gcc: `Check AT-SPI report validation`, `Install AT-SPI trial services`, `Trial native X11 and Wayland AT-SPI events` and the artifact upload after it. | Service installation, one client executable in the shared build, the report fixture, ten isolated cases and the upload. |
| [#169](https://github.com/isoduo/Isoduo/issues/169) focus, layout and shutdown trial | Linux desktop clang and gcc: `Trial Linux focus, layout and shutdown` and the artifact upload after it. | 40 serial session startups and probes, and the upload. |
| [#170](https://github.com/isoduo/Isoduo/issues/170) renderer session trial | Linux desktop clang and gcc: `Verify renderer trial reporting controls`, `Trial isolated Linux renderer sessions`, `Upload renderer session trial verdicts`. | The report fixture, 26 desktop launches and the upload. |
| [#171](https://github.com/isoduo/Isoduo/issues/171) default settings trial | Windows default settings trial, `default-settings-trial`: every step. `result.json` in its artifact gives the trial's elapsed time. | A runner of its own: checkout, toolchain setup, configure, build, Mesa installation, the two-appearance trial and upload. |
| [#172](https://github.com/isoduo/Isoduo/issues/172) demo interaction trial | Windows demo interaction trial, `demo-interaction`: every step. `demo-interaction-evidence.json` in its artifact gives the elapsed test time. | A runner of its own: checkout, toolchain setup, configure, build, Mesa installation, the first attempts and upload. |
| [#173](https://github.com/isoduo/Isoduo/issues/173) pointer trial | Windows pointer trial, `pointer`: every step. `pointer-trial-metadata.txt` in its artifact gives `runner_duration_seconds` from the timing start to the end of the trial. | A runner of its own: checkout, toolchain setup, configure, build, Mesa installation, geometry checks, the six cases and upload. |
| [#174](https://github.com/isoduo/Isoduo/issues/174) Axe.Windows trial | Axe.Windows trial, `axe`: every step. Windows native and rendering / Release: `axe_windows_*` fixtures in `Run rendering and remaining desktop tests`. | A runner of its own for the 26 scans, including download, build and upload, plus the fixtures in Render. |
| [#175](https://github.com/isoduo/Isoduo/issues/175) PR03 and PR04 | Windows native and rendering / Release: the `host_pr0*` tests in `Run Windows native and UI Automation tests`, `Capture PR04 V01 gallery (trial)`, `Verify PR04 gallery using workflow-relative paths`, `Save PR04 gallery for owner review`, `Check PR03 on the disposable runner profile (trial)`. | The ordinary tests, gallery capture, verification and upload, and the font trial on the shared Release build. |
| [#176](https://github.com/isoduo/Isoduo/issues/176) animation and reduced motion | Windows native and rendering / Release: `host_native` in `Run Windows native and UI Automation tests`; `drawing_area.motion_changes`, `drawing_frames_*` and `drawing_area_*` in `Run rendering and remaining desktop tests`. | The times of those tests on the shared Release build. No step or job of their own. |
| [#177](https://github.com/isoduo/Isoduo/issues/177) DG03 diagnostic output | Windows native and rendering / Release: `Trial the Windows diagnostic output (DG03)` and `Keep the diagnostic output trial result`. Rendering and Vulkan validation / Windows Debug: `Build the diagnostic output trial` and the trial and result steps of the same names. | The trial target (inside `Build Release` for Release), the capture and observer checks in both configurations and two uploads. |

## Release candidates only

[Release](../.github/workflows/release.yml) checks eligibility and both source
archives before drafting. A manual dispatch on `main` also runs the clipboard
and UIA stress suites against its full SHA. They are advisory until promotion,
see the [release stress gate](release-stress-gate.md). Ordinary or forced PRs,
archive checks alone, pushes, tags, scheduled runs, fallback and manual full
verification cannot supply them. Keep the private runs until promotion.

| Ordinary coverage | Candidate expectation and evidence | Repeat eligible for retirement | Remaining work |
| --- | --- | --- | --- |
| `serialized_contract` checks wire data, `clipboard_contract` checks native formats and `host_native` exercises selection, paste and contention. | Windows Release, isolated native clipboard. Require 100 numbered iterations **per appearance** of copy, paste and forced contention. After the hold, copy yields `Alpha`, paste yields `X Y` and saved clipboard text is restored. | Repeating that exact 200-iteration run after candidate promotion | Keep private clipboard stress until then. Preserve real service interoperability checks. |
| The ordinary full UIA client includes UIA18. | Windows Release, isolated focus and desktop. Require 20 complete client runs **per appearance** with case outcomes and process results for all 40 invocations. | Repeating that exact candidate UIA stress suite after promotion | Keep private UIA stress until then. Real IME, mixed DPI and author trials remain separate. |

Keep original attempts and per-iteration evidence. Once promoted, any required
failure, cancellation, unexpected skip, missing iteration or mismatched SHA
must prevent drafting. Require both stress suites and both archive jobs, then
recheck eligibility for the same candidate even if `main` advances. Keep Core,
Render and Linux eligibility and the independent optional UIA trial.

[ADR 0021](adr/0021-cpp-cmake-and-private-verification.md) still requires
author-machine verification before each release. Keep [manual publication](../README.md#releasing).
Keep procedures with the private tools. Store machine details, local logs,
screenshots and results outside GitHub. Record completion in the release notes.
