# Isoduo

A C++20 desktop UI framework. The public API is still evolving.

Code: [isoduo/Isoduo](https://github.com/isoduo/Isoduo).
Report bugs and request features in [Isoduo Issues](https://github.com/isoduo/Isoduo/issues).

Consumers use `<isoduo/...>`,
`isoduo::`, `find_package(Isoduo)` and `Isoduo::` CMake targets; build options use
`ISODUO_*`. Configure a fresh build directory and install into a clean prefix.
The settings-demo data directory is `%APPDATA%/Isoduo/SettingsDemo`.
Old settings headers, rich clipboard payloads and
diagnostic exports remain readable; new output uses `isoduo-settings-demo`,
`Isoduo.RichText.1` and `ISODUODIAG 1 0`. Old menu command IDs have changed to `isoduo.*`.

## Linux core build and tests

With CMake 3.25 or newer, Ninja, and Clang or GCC with C++20 standard-library headers and a linker already on the Linux system, run from the checkout or an unpacked source archive:

```sh
cmake --workflow --preset linux-clang-release-core
```

The workflow builds the core from the checked-in sources and runs the headless CTest suite. Use `linux-clang-debug-core` for Debug. With GCC, use `linux-gcc-release-core` or `linux-gcc-debug-core`. Each preset writes to its own directory under `build/`.

Local builds can run without Git or Clang analysis tools. Git 2.23 or newer
enables the verification preview fixture. The [analysis preview fixture](cmake/ci/AnalysisPreview.md)
also needs clang-tidy, clang-query and clang-scan-deps. Missing preview tools
leave the ordinary checks in place. CI requires all four tools.

On Linux or WSL with unprivileged user and network namespaces enabled, configure, build and test without network access using:

```sh
unshare --user --map-current-user --net env -u DISPLAY -u WAYLAND_DISPLAY cmake --workflow --preset linux-clang-release-core
```

`word_select` exercises the portable selection and fallback behavior. `word_select_icu`
uses the installed system dictionary and skips when it is unavailable. To require
that the real dictionary cases run, invoke `isoduo_word_select_tests --require-icu`.
On Linux, the `word_select_icu_unavailable` CTest case uses a process-local fixture
to exercise fallback with the ICU entry points unavailable.
Linux Core builds and installed consumers need only the platform dynamic loader.
Dictionary mode optionally loads the system ICU runtime (`libicuuc.so.60` through
`libicuuc.so.99`, or `libicuuc.so` with unversioned exports) and its CJK break data.
Ubuntu 26.04 provides these through `libicu78`. Core needs no ICU development
package, and can build and run offline with or without the runtime.

## Linux sanitizer checks

Use Linux Clang with its sanitizer runtimes, LLVM's symbolizer, the native
desktop development dependencies below, and `dbus-run-session`. The
sanitizer job runs the primary headless suite and three AT-SPI callback
lifetime cases. The AT-SPI cases use private D-Bus sessions and require no
display. Three isolated probes require fatal, symbolized diagnostics from
ASan, UBSan and LSan.

From the revision named in the CI report, run:

```sh
cmake --preset linux-clang-sanitizers
cmake --build build/linux-clang-sanitizers
cmake -DBUILD_DIR="$PWD/build/linux-clang-sanitizers" \
  -DREPORT_DIR="$PWD/build/linux-clang-sanitizers/report" \
  -P cmake/ci/RunLinuxSanitizers.cmake
```

CI retains the original symbolized results, per-case timings and reproduction
commands in the sanitizer report artifact. A required case that is absent or
skipped fails the reporting step.

## Linux ThreadSanitizer trial

Use the separate `linux-clang-tsan` preset for concurrency checks. It builds
the desktop library, so it needs the Linux desktop packages and `xvfb`.

```sh
cmake --preset linux-clang-tsan
cmake --build build/linux-clang-tsan --target isoduo_tsan_control isoduo_host_claim_tests isoduo_tests isoduo_diagnostic_queue_tests isoduo_desktop_post_tests
ctest --test-dir build/linux-clang-tsan -L thread_sanitizer --no-tests=error --output-on-failure --output-junit tsan.xml
```

The controls exercise the same two-thread workload with and without atomic
synchronization. Both must pass before the framework cases run. The framework
cases cover competing host claims, enforcement of UI-thread ownership, renderer
diagnostics pushed from other threads while the owner drains the queue, and
`Desktop::post` from a worker thread, including a rejected empty post. The post
cases run under a private X11 server and without a session bus, so they do not
cover the accessibility bridge. They also render without llvmpipe's worker
threads.
Runner memory-layout errors in the controls are reported separately from
the expected race. The CI artifact includes per-case timing, report output
and the build revision. Use those timings to evaluate the cost on the same
runner before making the trial a required check.

Wayland posting, graphics driver threads, Windows posting and UI Automation
threads, and system libraries built without instrumentation are outside this
coverage. Keep UI operations on their owning thread.

While it is a trial, a failure leaves the workflow green. The verification
verdict table lists it as `thread_sanitizer` / `trial`. Promote the job to a
required check after all of these hold:

- 20 consecutive hosted runs of the job on `main` and pull requests, over at
  least 14 days, pass with the current case list.
- None of those runs needed a rerun, a suppression or a timeout change, and
  none reported a runner incompatibility.
- The slowest of those runs takes at most 20 of the job's 25 minutes.

Promotion removes `continue-on-error` and marks the check as required in the
verification plan. A real race report is a defect to fix. It restarts the
count, as does adding a workload.

## Linux native desktop build

Install CMake, Ninja, Clang or GCC with C++20 support, pkg-config, and development
packages for EGL 1.5, X11, X11-XCB, XCB, Wayland 1.22 or newer, xkbcommon,
Fontconfig, GIO, and Pango. The build also needs `wayland-scanner` and the protocol XML
from `wayland-protocols` 1.31 or newer. On Ubuntu these packages are `libegl-dev`,
`libx11-dev`, `libx11-xcb-dev`, `libxcb1-dev`, `libwayland-dev`,
`libwayland-bin`, `wayland-protocols`, `libxkbcommon-dev`,
`libfontconfig-dev`, `libglib2.0-dev`, and `libpango1.0-dev`.
The Linux settings demo uses Zenity for renderer recovery. When GTK 3 development
files (`libgtk-3-dev` on Ubuntu) are available at configure time, the build also
produces `isoduo_settings_recovery_dialog`. Keep this optional executable beside
the demo so it can open the recovery dialog if Zenity is unavailable or fails.
A dirty draft stays open if neither prompt can run. The demo builds the prompt from
public interfaces only: `NativeWindow` and `Desktop::post`, which brings the
prompt's answer back to the desktop thread. On X11 the prompt is attached to the
main window through `NativeWindow::windowId`: Zenity gets `--attach=XID`, and
because Zenity 4 accepts but ignores that option, the demo also sets
`WM_TRANSIENT_FOR` on the Zenity window; the GTK helper makes itself transient
for the same XID. On Wayland the prompt opens unparented: an external prompt
process cannot reliably be made a child of another client's surface. This is a
known platform limit.

When opening an X11 input method, Isoduo preserves an application's configured
`LC_CTYPE`. If it is still `"C"`, Isoduo temporarily selects the session locale
under a lock shared by X11 hosts and restores `"C"` before releasing the lock.
Other application threads can observe this change. Applications that use
locale-sensitive operations on other threads should call `setlocale(LC_CTYPE, "")`
at startup, before creating threads or desktops. If the input method cannot
open, the X11 window continues without it.

The Linux host reads the desktop's animation preference at creation. GNOME
provides enable-animations and reduced-motion settings. Xfce can provide the
optional `Gtk/EnableAnimations` setting through Xfconf. When the preference is
unavailable, animations stay enabled. Focus indicators follow Isoduo's automatic
rules unless the application sets a different focus indicator mode.

```sh
cmake --workflow --preset linux-clang-release
./build/linux-clang-release/isoduo_edit_form_web
```

The desktop workflow builds without running tests. Use `linux-clang-debug` for Debug. With GCC, use `linux-gcc-release` or `linux-gcc-debug`.

CTest `linux_x11_events` checks how the X11 window translates native events. It runs in its own Xvfb server
(Ubuntu packages `xvfb` and `xauth`) and fails without one:

```sh
ctest --test-dir build/linux-clang-release --no-tests=error --verbose -R '^linux_x11_events$'
```

The CTest cases under `wayland_window.` check how the Wayland window handles keyboard, pointer, seat, shell, surface,
output, scale, frame and registry events. They serve the protocol from inside their own process, so they need no
compositor and skip nothing. They do not show how a real compositor behaves.

```sh
ctest --test-dir build/linux-clang-release --no-tests=error --verbose -R '^wayland_window[.]'
```

CTest `linux_x11_clipboard_events` and `wayland_clipboard_events` check reading, supplying and losing the clipboard
in the two native backends, without touching the desktop's clipboard. The X11 one runs two connections in its own
Xvfb server; the Wayland one serves the protocol from inside the test process. Neither covers a real desktop's
clipboard manager or compositor; `isoduo_linux_clipboard_native` remains the manual check for that.

```sh
ctest --test-dir build/linux-clang-release --no-tests=error --verbose -R 'clipboard_events$'
```

CTest `linux_x11_clipboard_repaint` and `wayland_clipboard_repaint` run the desktop host and check that a pasted or cut
value reaches the screen without further input. They need the same two private sessions and software EGL. Neither
covers a real desktop's compositor or a hardware renderer.

```sh
ctest --test-dir build/linux-clang-release --no-tests=error --verbose -R '_clipboard_repaint$'
```

`DesktopConfig::backend` is a `std::optional<DesktopBackendKind>` and is empty by
default, which selects the backend automatically. On Linux this
uses `XDG_SESSION_TYPE` when it names Wayland or X11, then checks for a configured
Wayland connection before checking `DISPLAY`. An explicit `wayland` or `x11`
selects that native connection. If it fails, `StartupFailure::backend` identifies
the selected backend; it is empty only when automatic selection finds no native
session. Linux `nativeWindow()` returns a borrowed tagged reference:
a `wl_display*` and `wl_surface*` on Wayland, or a `Display*` and XID on X11.
It is valid while the native window lives, including across a renderer rebuild.

## S1 minimal edit form

[The V01 edit form](examples/edit_form/README.md) composes labels, buttons, and a single-line field with typed handles and explicit application data connections. The same form runs with Minimal Web and Material-inspired appearances.

```powershell
cmake --workflow --preset windows-clang-cl-release
.\build\Release\isoduo_edit_form_web.exe
.\build\Release\isoduo_edit_form_material.exe
cmake --workflow --preset windows-clang-cl-release-core
```

Run these commands in an x64 Visual Studio Developer Command Prompt. Replace
`release` with `debug` for a Debug build. Each workflow configures, builds and
runs CTest. For a build only, run `cmake --preset <name>` followed by
`cmake --build --preset <name>`. Use `ctest --preset <name> -R <regex>` to run
selected tests. Install with `cmake --install build/Release --prefix <path>`,
using `build/Release-core`, `build/Debug` or `build/Debug-core` for the other variants.
CMake writes the commit and working-tree dirty flag to `source-revision.txt` in the build directory at configure time. Both fields contain `unknown` when Git or the checkout metadata is unavailable.

For MSVC (cl.exe), use the same commands with `windows-cl-debug`,
`windows-cl-release`, `windows-cl-debug-core` or `windows-cl-release-core`.
Each cl.exe preset builds in `build/<preset-name>`.

The Windows build requires Visual Studio C++ Build Tools, the Windows SDK, CMake and Ninja. The clang-cl presets also require clang-cl. Core-only builds omit the native host, OpenGL and font dependencies. The [independent consumer](examples/consumer/main.cpp) shows assembly, validation and layout using only public headers.

Applications retain the handles returned by `Ui::addTextField`, `addButton` and `addLabel`; the layout accepts those handles. Each `Ui::addX` makes a component of its own type (`ComponentKind`), so the `ComponentConfig` it takes names none: write `ui.addButton({.id = "profile.save"})`. A read source (`isoduo::Source<T>`, here `Source<std::u16string>`) supplies the application-owned value and notification subscription, while a separate explicit immediate, confirmed, or confirmation-group connection supplies the write action. For example:

```cpp
std::u16string model = u"Initial";
std::function<void()> notify_source;
auto created = isoduo::Ui::create();
if (!created) return 1;
auto& ui = **created.get();
auto nameResult = ui.addTextField({.id = "profile.name"});
auto saveResult = ui.addButton({.id = "profile.save"});
if (!nameResult || !saveResult) return 1;
auto name = *nameResult.get();
auto save = *saveResult.get();
name.connectSource({[&] { return model; }, [&](std::function<void()> notify) {
    notify_source = std::move(notify);
    return [&] { notify_source = {}; };
}});
ui.connectConfirmation(save, {name}, [&](const std::vector<isoduo::ConfirmFieldChange>& changes) {
    model = std::get<isoduo::Change<isoduo::TextFieldHandle>>(changes[0]).value;
    if (notify_source) notify_source();
    return isoduo::ConfirmationResult{};
});
auto changed = name.setValue(u"Station");
auto saved = save.invoke();
auto description = name.describe();
```

`Ui::create()` returns an owning `std::unique_ptr<Ui>` in a query. Keep the owner alive while using the environment.
It returns `Status::failed` if creation cannot complete. Use `Query::get()` to access a value. It returns a null pointer
for failure or an absent value. Check `Result::status` for operations that return only a status and message.
`SemanticTree::subscribe()` returns a `Query<Subscription>`. Check the query before moving out the
subscription, and keep the subscription alive while receiving events.
Drafts and field history are separate from applied application data. See the consumer example for the complete connection setup.

Layout trees still compose with `layout::column({…})` and the other builders. Check a standalone
builder's `Node::status` for allocation failure. Passing a failed tree to `arrange()` returns an empty failed
`Frame` and stops that UI. Invalid layout arguments still surface as `invalidValue` through `Frame::result`.
Standalone `wrap`, `wrapMarked`, and `wrapLines` return queries with the lines on success.

An open dialog's panel is never taller than the window less a margin. Content taller than the panel scrolls inside it
by itself: the wheel, the scrollbar, the keyboard and focus movement (Tab, Shift+Tab, `focus()`) reach every component,
and the application provides no `ScrollState` for it. The dialog keeps the scroll position, and each opening starts at
the top. Content that fits is laid out as before. A dialog whose content is itself a `layout::scroll` node keeps that
viewport and gets no second one.

If you provide a custom `TextMeasure`, override `measureText` and `measureLineHeight`. Use
`measureStyledText` and `measureTextApart` to customize styled runs and per-character justification.
Direct measurement methods return queries, including when an implementation throws. If a custom measurement
throws while arranging a UI, `arrange()` returns an empty failed frame and records an application exception.

The standalone text, menu ID, palette contrast, and font helpers also use checked queries. A failed query has
no payload. `menuTargetId()` reports `notFound` if the ID has no menu owner. `Frame::menuItemAt()` returns
a pointer to a row in the frame's overlay storage, or null outside the rows. Use the pointer while that
storage remains intact. `paletteRoles()` returns a span over static role names.

Check `EditSession::updateComposition()` before relying on the new preedit. A failed update preserves the
previous composition. Check `Subscription::reset()` when explicitly disconnecting. It consumes the callback
even when the callback throws and reports `failed`. A callback that throws during move assignment or
destruction terminates the process.

Direct `Appearance` calls return checked queries. Custom appearances override the protected
`onName`, `onPalette`, `onRadius`, `onArrangeTextField`, `onButtonHeight`, and `onButtonPadding` hooks.
Optional hooks keep variant and density forwarding. `onComponentPresentation()` can point to the
appearance's own wording and dimensions, and `onComponentPresentation(Density)` can supply a density-specific
value. Direct callers receive an owned presentation. A custom appearance exception during arrange or native
painting stops the affected UI and records the hook that failed.

`systemFontCatalog()` returns a query containing a pointer to the immutable process snapshot.
`FontCatalog::resolve()` returns a query containing the resolved family and its fallback choices.
A resolution for an unavailable requested family still succeeds with `requestedAvailable == false`.

A list keeps no draft, so it only writes immediately, and its write gets a change record like every other field: `value` is the newly selected item, `origin` the item the source held just before. When `setItems` drops the selected item (leaves it out, or keeps it but disabled), the write gets no value and that item as `origin`. A label reads its text from a read function, or from a full read source when background work changes the text, so that a notification repaints it:

```cpp
std::optional<isoduo::OptionValue> selection;
std::function<void()> selectionChanged;
list.connectSource({[&] { return selection; }, [&](std::function<void()> notify) {
    selectionChanged = std::move(notify);
    return [&] { selectionChanged = {}; };
}});
list.connectImmediate([&](const isoduo::Change<isoduo::ListHandle>& change) {
    selection = change.value;  // change.origin: the selection before
    if (selectionChanged) selectionChanged();
    return isoduo::Result{};
});
title.connectSource([&] { return u"Templates"; });                      // text changes only through the screen
clock.connectSource({[&] { return now_text(); }, subscribe_to_clock});  // a notification repaints
```

If the source reconnects during the successful selection read that prepares `ListHandle::select()` or
`ListHandle::setItems()`, the pending operation returns `Status::busy`. It leaves the items and candidate as
the nested calls left them and skips the write callback. The application can start a separate operation after
the call returns to use the new source. If the write callback has already started, it finishes once and the
operation reports its result under the usual failure and removal rules.

Every handle kind (`TextFieldHandle`, `ButtonHandle`, ..., `DialogHandle`, `TooltipHandle`, `ContextMenuHandle`) compares with `==` against handles of its own kind: two handles are equal when they control the same thing now. Two default-constructed handles are equal and differ from every real one; a button removed and created again under the same id gives a different handle (the old one keeps answering `notFound`); the same id in another `Ui` is a different handle; a context menu attached again to a recreated target is the same handle, since the old handle controls the new attachment. Comparing handles of two kinds (`TextFieldHandle == CheckboxHandle`) does not compile, and `ComponentHandle` and `ConfirmField` compare through their alternatives. Handles have no hash.

Application code can permanently remove a label, text field, button, checkbox, radio group, slider, progress display,
dropdown or list with `handle.remove()`. Acceptance immediately makes every operation on that instance answer
`notFound` and ignores source notifications; the next safe point cancels its subscription and releases its state.
Columns, rows and grids collapse its space and gaps. Reusing its id creates a new instance; old handles and saved source
callbacks stay invalid. Removal has no semantic verb, and tabs, navigation lists and overlays have no removal entry point.

Removing a field discards its draft and IME preedit, skips its `onBlur`, and still reports the focus move to the host.
A confirmation group submits only its remaining fields; removing the last field releases the group action and leaves the
button's enabled state unchanged, ready for `bind` or another group. Dialog members, initial/fallback focus targets and
dialog name labels refuse removal with `invalidValue`. Removing a name label restores its target's fallback name with
one semantic name-change event. Removing its target leaves the label on screen, and the label names a new component
created under the same id.

## Component and semantic snapshots

`handle.describe()` returns a `ComponentSnapshot` for application code; `ui.semantics().get(ref)` returns a
`NodeSnapshot` for accessibility, tests and AI operations. Both are copies of the state at query time. Their common
fields have the same meaning and values for a component, including the component-level `verbs` (`Verb` is the only
public action vocabulary). Items stay in `ComponentSnapshot::items` and in semantic child nodes identified by
`{component id, option value}`. Application-only fields such as `sourceConflict`, `candidate` and `labels` stay in
the component snapshot; bounds, instance identity and label relationships stay in the node snapshot.

The 24 common fields are declared once in the owning `CommonState` base in `core.hpp`; both snapshots inherit it,
so field access stays `snapshot.name` or `snapshot.verbs`. Each complete snapshot has its own defaulted `==`,
including its base and its own fields (`items` for components, `bounds` for nodes). Comparing the two
`const CommonState&` parts compares every common field, including ones added later. Snapshots keep their copied
values after the queried component changes or is removed.

- `visible` means there is positive on-screen area after the latest arrangement and the component is not hidden.
  Both snapshots use the same clipped bounds, including attached label lines. Before the first arrangement it is false.
- A label's `name` and `value` both contain its displayed text. `focused` means keyboard input goes there now;
  while a context menu is open, components report false.
- An item's `enabled` is its own setting. Parent restrictions determine whether its `verbs` offers `select`;
  the UIA adapter combines parent and item availability for `IsEnabled`.
- `writingMode` and `verticalDigits` are optional and present only on labels. Sliders expose `range`.
  Multi-line fields expose one optional `TextFieldScroll` as `scroll`, with `firstLine`, `visibleLines` and `lineCount`.

The `snapshots` CTest compares every common field and item state across all built-in kinds, with one driver per state.

## Multi-line text fields

Public names distinguish writable fields (`Change<Field, Value>`, `ConfirmField`, `ConfirmFieldChange`,
`ConfirmFieldError`) from the text-field component (`ComponentKind::textField`, `Ui::addTextField`,
`TextFieldHandle`, `Role::textField`). General text layout and styling keep names such as `TextAlign` and `TextStyle`.
An appearance arranges a text field with `arrangeTextField(width, TextFieldHeights, scale[, density])`, returning
`TextFieldLayout`; `Placement::textField` holds that geometry and `Placement::view` holds its multi-line `TextFieldView`.
Multi-line scroll snapshots are `TextFieldScroll`, and `ScrollRegion::textField` identifies a text field's scrollbar.
The unused `Appearance::field()` and `FieldParts` are removed. Renamed public names keep no aliases.

A text field is single-line unless it is created with `multiline`. The choice is fixed at creation; everything else about the field (data connections, confirmation groups, history, semantic role `Role::textField`) is unchanged, and a single-line field behaves exactly as before.

```cpp
auto added = ui.addTextField({.id = "item.note", .maxLength = 200,
                             .multiline = true, .visibleLines = 3});
if (!added) return 1;
auto note = *added.get();
note.setVisibleLines(5);                         // reflows at once
note.setScrollLine(2);                           // first visible display line
auto first = note.scrollLine();                   // Query<unsigned>
ui.semantics().perform({"item.note"}, isoduo::Verb::scroll, 4);  // the same operation, same Status values
```

- **Value.** A line break is one LF (`\n`) and counts as one character toward `maxLength`. A value containing CR, or any other control character, is invalid wherever a value enters (initial value, source, `setValue`, semantic `setValue`). Pasted CRLF, lone CR and lone LF each become one LF; copy and cut hand the clipboard LF, which the Windows clipboard stores as CRLF and the Linux (Wayland and X11) clipboards keep as LF. Single-line fields still turn pasted breaks into spaces. ComponentSnapshot and UI Automation report the value with its LF characters.
- **Keys.** Enter and Shift+Enter insert a line break (one undo entry each) and never reach Enter shortcuts; Ctrl+Enter does, so an application can make it "OK". Tab still moves focus. Enter while an input method is composing belongs to the input method. Up/Down move by display line (a wrapped piece counts) and keep their column; Home/End go to the line's start/end, Ctrl+Home/Ctrl+End to the text's; PageUp/PageDown move `visibleLines` lines. Shift extends the selection.
- **Layout.** The height is exactly `visibleLines` lines. Long lines wrap at the field's edge like labels; there is no horizontal scrolling. The scrollbar's width is always reserved, so the first lines never re-wrap when the scrollbar appears; the thumb shows only when the text overflows.
- **Scrolling.** The scroll position is the index of the first visible display line, so it keeps its meaning across text size and density changes (the same text stays on top). It follows the caret when the caret moves, never moves the caret, and never snaps back after the wheel or the thumb scrolled it. The wheel scrolls the field first and passes to the page at the ends. Inside an open dialog the dialog's own scrollable content (this field included) takes the wheel and the thumb; the page behind still does not. A position past the last page is `Status::invalidValue` for both entry points.
- **Pointer.** A click puts the caret on the pointed line and column; a drag selects across lines and, above or below the field, scrolls a line per step (the desktop host repeats it on a timer).
- **Layout data for application and host code.** After `arrange`, `Placement::multiline` fields carry `Placement::view` (`TextFieldView`: every display line with its UTF-16 range and caret stops, the first visible line, the track and thumb). `Frame::textOffset(handle, x, y)`, `Placement::caretX/caret_y/caret_rect` and `Frame::selectTo` read it. A host that can lay out again on demand registers `UiState::onRelayout` (the desktop host does) so cursor keys never see stale lines.
- **UI Automation.** The text pattern reads and moves by `TextUnit_Line` (display lines) and `TextUnit_Paragraph` (LF-separated lines); a vertical-only scroll pattern reads and sets the scroll position.

Out of scope here: growing with content, horizontal scrolling or a no-wrap mode, Tab characters, alignment and line spacing and vertical text. Styled text is the [rich text option](#rich-text-fields) below.

## Word and paragraph selection

Text fields (single- and multi-line) select by word and paragraph. Double click selects the word under the pointer and the spaces after it (a punctuation mark or a run of spaces on its own; at the end of a line, that line's last word). Triple click selects the whole text of a single-line field, or the LF-separated paragraph of a multi-line one. Holding the button after either and dragging grows the selection by words or paragraphs, and the first word or paragraph stays selected. Ctrl+Left/Right move to the previous/next word start (spaces skipped, each punctuation mark and each LF a stop), Ctrl+Shift+Left/Right extend, and Ctrl+Backspace/Delete delete up to the same stop (only the selection when there is one; one undo step each).

```cpp
note.setWordSegmentation(isoduo::WordSegmentation::perCharacter);  // dictionary (default) | perCharacter | scriptRun
auto word = note.wordAt(12);                 // Query<TextSpan>: what a double click there selects
auto stop = note.nextWordStop(12);          // where Ctrl+Right goes
note.doubleClick(12);                        // select it, and arm a drag that grows by words
ui.semantics().perform({"item.note"}, isoduo::Verb::selectParagraph, 12);  // the same operations, same Status values
```

- **Where words are.** `dictionary` (the default) asks system ICU for `zh_TW` word boundaries, so Chinese is cut into words. ICU is loaded on first use from System32 on Windows and from the system's shared libraries on Linux. If the dictionary is unavailable, the field falls back to `perCharacter`. `wordSegmentation()` reports the requested mode and `wordSegmentationInUse()` reports the effective mode. `perCharacter` gives each Chinese or Japanese character its own word and keeps runs of Latin letters and digits together. `scriptRun` also keeps Chinese or Japanese runs together. The two rule modes split each punctuation mark and keep runs of spaces together. Dictionary boundaries follow the installed ICU version. Every mode treats each LF as a separate word.
- **Clicks.** The desktop host reads `GetDoubleClickTime()` and `SM_CXDOUBLECLK/SM_CYDOUBLECLK` on each press and lets core count: a press counts as the next click when it comes within the double-click time of the previous one and inside the box centered on the first press; the fourth press is a single click again. Core takes an injectable clock and settings (`UiState::setClickClock/set_click_settings`) and the press entry `UiState::textPointerDown`, so tests never depend on a real clock.
- **Read-only and disabled.** A read-only field selects and moves by words, and Ctrl+Backspace/Delete answer `Status::readOnly`. A disabled field does nothing (`Status::disabled`). Clicks during input-method composition behave like a single click does.
- **Programmatic control.** `TextFieldHandle::setWordSegmentation / wordSegmentation / wordSegmentationInUse / wordAt / paragraphAt / nextWordStop / previousWordStop / selectWord / selectParagraph / doubleClick / tripleClick`, and the semantic `Verb::setWordSegmentation / selectWord / selectParagraph / doubleClick / tripleClick` with `SemanticTree::textUnit` and `wordStop`, share one set of functions.
- **UI Automation.** `TextUnit_Word` uses the same boundaries (a word keeps the spaces after it; each punctuation mark, each LF and a run of spaces on its own are units) and `TextUnit_Paragraph` the LF-separated paragraphs, through `ExpandToEnclosingUnit`, `Move` and `MoveEndpointByUnit`. `TextUnit_Line`, `Page` and `Format` are unchanged.

## Rich text fields

A multi-line field created with `rich = true` holds **plain text plus style spans** (`isoduo::RichText`): bold, italic, underline and a named color. The option exists for multi-line fields only (`invalidValue` on anything else) and is fixed at creation; a plain field behaves exactly as before. Labels stay plain text.

```cpp
auto added = ui.addTextField({.id = "item.note", .multiline = true, .visibleLines = 3, .rich = true});
if (!added) return 1;
auto note = *added.get();
note.setColors({{"red", {176, 0, 32}, {255, 138, 148}}});          // name, light value, dark value
note.connectRichSource({[&] { return model; }, subscribe});        // Source<RichText>: read() -> RichText
note.connectRichConfirmed([&](const isoduo::Change<isoduo::TextFieldHandle, isoduo::RichText>& c) { model = c.value; return isoduo::Result{}; });
note.setStyle(0, 2, {.bold = true});                                // a range of the committed text
note.toggleStyle(isoduo::StyleAttribute::underline);                 // what Ctrl+U does: the selection, or the typing style at a caret
note.applyStyle({.color = "red"});                                  // set the selection's color (caret only: the typing style)
auto value = note.richValue();                                      // Query<RichText>: text + spans in normal form
```

- **Value.** `RichText { std::u16string text; std::vector<StyleSpan> spans; }`, a span being `{start, length, bold, italic, underline, color}` in UTF-16 offsets. The text follows the multi-line rule (LF only) and `maxLength` counts text characters only. Only styled text is listed. `normalizeRichText` (applied to everything that enters a rich field) sorts the spans, drops empty and plain ones and merges adjacent spans of equal style, so equal content always reads back as an equal value; spans that overlap, run past the text or start/end inside a surrogate pair are `Status::invalidValue` and leave the field unchanged. The framework parses no markup language.
- **Colors.** A color is a name in the value; the field's list (`setColors`, replaceable at run time, repainted at once) gives each name a light and a dark value, so a theme switch recolors the text. No name means the theme's normal text color. A name that is not in the list is drawn in the normal color and kept in the value (an application that removed a color, or text pasted from another application, loses nothing). A disabled field is drawn muted.
- **Keys.** Ctrl+B / Ctrl+I / Ctrl+U are taken by a focused rich field before any application shortcut on the same chord (any other field leaves them to the application). With a selection the attribute is applied to all of it unless all of it already has it, then removed. With a caret only, the next typed text changes: it ends when the caret moves or text is inserted. There is no built-in toolbar or menu and no color shortcut: an application calls `toggleStyle` / `applyStyle` from its own buttons.
- **Typed text** takes the style of the character before the caret, or of the one after it at the start of a paragraph (an empty paragraph is plain); a temporary typing style from Ctrl+B etc. wins. `typingStyle()` / `setTypingStyle()` read and set it. An IME preedit is shown in the style it will take.
- **Faces.** A family's real Bold / Italic / Bold Italic file is used when the system has one (Microsoft JhengHei Bold, Segoe UI Bold and so on); otherwise the regular face is synthesized (heavier outline and wider advance for bold, a sheared outline for italic), fallback fonts included. Wrapping and caret stops use the real widths, and the glyph cache keeps the four looks of a glyph apart. Underline is a thin rectangle under the run.
- **Clipboard.** Copy and cut write plain text (CRLF on Windows, LF on Linux) and, beside it, the framework's private payload (`Clipboard::writeRich`; the Windows host registers the format `Isoduo.RichText.1`). Pasting between rich fields keeps the styles; text from elsewhere is pasted as plain text in the typing style. A payload that does not belong to the plain text beside it is ignored. Plain fields only ever take the plain text. Custom clipboards implement `writeText` and `readText`. Override `writeRichText` and `readRichText` to carry the private payload. Direct reads report `Status::failed` when a callback throws and direct writes return false. A callback that throws while Isoduo is processing clipboard input stops the affected UI.
- **History and data connections.** One style application is one undo entry. Rich fields connect with `connectRichSource` / `connectRichImmediate` / `connectRichConfirmed` (the plain `connect_*` answer `notSupported`, and these answer `notSupported` on a plain field); a confirmation group takes them through `Ui::connectConfirmation` (a `Change<TextFieldHandle, RichText>` per rich field). A source value that does not normalize is ignored like any invalid source value; a source that differs only in styles counts as a different value (conflicts, `useLatest`, `resetToSource`).
- **Semantic layer and UI Automation.** `NodeSnapshot::rich / styles / typingStyle`; `Verb::setStyle` (`StyleEdit{begin, end, change}`), `Verb::setTypingStyle` (`TextStyle`) and `Verb::setValue` with a `RichText`, all admitted like the typed calls and listed in snapshot `verbs`; property event `styles`; `SemanticTree::textColor(ref, name)` gives the color a name paints in right now. The text pattern reports `UIA_FontWeightAttributeId` (400 / 700), `UIA_IsItalicAttributeId`, `UIA_UnderlineStyleAttributeId` (0 / single) and `UIA_ForegroundColorAttributeId` of the current theme, `UiaGetReservedMixedAttributeValue` for a range that mixes values, and `FindAttribute` for the four attributes.

Out of scope: rich labels and single-line rich fields, per-run alignment, size or font family, strikethrough, super/subscript, links, lists, images, RTF / HTML / Markdown input or output, a built-in toolbar or context menu, free RGB colors.

## Justified text

Labels and text fields take `TextAlign::justify`; labels also take `TextAlign::distribute`. Both are set at creation (`ComponentConfig::textAlign`) or at run time (`setTextAlign`, semantic verb `setTextAlign`).

- **justify** stretches every display line to the full width except the last line of a paragraph (the line before an LF, or the end of the text), which stays left-aligned. A single-line text field therefore looks left-aligned. **distribute** also stretches the last line and a one-line text (a form label such as `姓　名`); a text field refuses it with `Status::invalidValue` and stays unchanged.
- **Where the extra width goes** is `JustifyMethod` (`ComponentConfig::justifyMethod`, `setJustifyMethod`, semantic verb `setJustifyMethod`, read back with `justifyMethod()`; only used while the alignment is justify or distribute). `automatic` (default): around every CJK character and full-width punctuation mark and after every ASCII space or ideographic space (U+3000, which stays with the character before it); punctuation is never compressed and a Latin word is never widened inside. `spaces`: only after ASCII spaces, so a Chinese-only line stays left-aligned. `perCharacter`: between any two characters, Latin letters included; such a line is drawn piece by piece, so ligatures such as `fi` do not form.
- **Shared rules.** Width is added only between whole characters (a base with its variation selector, or an emoji sequence, is never split; the unit is the shaping cluster). Trailing spaces neither count toward the width nor receive any. A line with nowhere to stretch is left-aligned. The added width sits on top of the font's own spacing and kerning.
- **Caret, selection and pointer.** All of them use the stretched, drawn positions: `TextFieldLine::run` stops include the added width, `TextFieldLine::segments` / `Line::segments` list the drawn pieces (each starts at its own x). Typing re-spreads the line being typed in, which is expected. A caret at a gap is drawn at the start of the next character.
- **Rich text.** A justified line of a rich field is also cut at every style boundary (no width is added there), so each drawn piece lies inside one run and keeps its face and color; a run's underline spans the gaps added inside it. Caret, selection, hits and drawn glyphs read the same positions as in plain text.
- **Vertical labels.** Justify and distribute read as top alignment there; the justification method is ignored.
- **User setting (WCAG 1.4.8).** `PresentationSettings::justifyAsLeft` (default off, applied by `Ui::setPresentation`) draws every justified and distributed text left-aligned. The property values do not change; UI Automation then reports `HorizontalTextAlignment_Left`, otherwise both values report `HorizontalTextAlignment_Justified`. The settings demo's **Appearance and Text** page saves this setting through the **Align Justified Text to the Left** checkbox.
- **Not included:** punctuation compression or squeeze-before-stretch (Mainland style), hyphenation, a separate last-line alignment property, soft line breaks, justified vertical text and per-run alignment in rich text.

## Context menus

A context menu is a short list of commands opened beside a component by the right mouse button (on release), the menu key or Shift+F10. One menu is open per window; it is drawn inside the window like a dropdown's list (flipped left and up near the window's edges, scrollable when the window is too small) and never changes which component has focus.

- **Built-in items.** Every text field has **Undo**, **Redo**, **Cut**, **Copy**, **Paste**, **Delete** and **Select All**, with access keys U, R, T, C, P, D and A. These run the same operations as Ctrl+Z, Ctrl+Y, Ctrl+X, Ctrl+C, Ctrl+V, Delete and Ctrl+A. Rich text fields also have **Bold**, **Italic** and **Underline**, with access keys B, I and U. The menu displays command names and shortcut hints. Access keys are available through the keyboard and accessibility APIs. Items are disabled when they cannot act (nothing selected, empty clipboard, nothing to undo, read-only field).
- **Attaching a menu.** `ui.addContextMenu(component, items, mode)` works on any component. `MenuItem` has an id (not starting with `isoduo.`), a label, enabled, an optional quick-key letter, a shortcut hint (display only: it registers no shortcut) and the code to run, which receives the component and, for a list, the clicked row. `MenuItem::divider()` is a separator. `MenuMode::append` (default) puts the items after the built-in ones, `replace` shows only yours, `off` disables the field's menu. The returned `ContextMenuHandle` adds, removes, updates and enables items at any time, also while the menu is open.
- **From code.** `ui.openContextMenu(component, position, row)`, `closeContextMenu()`, `contextMenu()` (items with their availability), `invokeMenuItem(id)`. A disabled component returns `disabled`; a background component behind a modal dialog returns `blockedByModal`.
- **Keyboard.** Up/Down (skipping separators, wrapping), Home/End, Enter and Space run the highlighted item; a quick-key letter runs its item, or when several share it moves to the next one. Esc, Alt, F10, a click outside or the window losing activation close the menu; the click that closes it reaches nothing underneath. Disabled items can be highlighted but not run.
- **Semantic layer and UIA.** While open, the component has a `Role::menu` child (`menuNodeId(id)`, `"<id>/menu"`) named **Context menu**, with `menuItem` and `menuSeparator` children; `Verb::contextMenu` opens it, `invoke` on an item runs it, `cancel` on the menu closes it. UIA sees Menu / MenuItem / Separator, `AccessKey`, `AcceleratorKey`, `IsEnabled`, the Invoke pattern, and `MenuOpened` / `MenuClosed` events.

Out of scope here: submenus, check marks and icons, menus outside the application window, an application menu bar and touch long-press.
## Vertical labels (display only)

A label can be set vertically: text runs top to bottom, columns from right to left, laid out by the Taiwan Ministry of Education rules. Editable vertical text and read-only text fields are not covered.

```cpp
auto added = ui.addLabel({.id = "about.note", .value = u"Isoduo 設定管理示範（第 12 版），謹此致謝。",
                          .writingMode = isoduo::WritingMode::vertical});
if (!added) return 1;
auto note = *added.get();
auto page = isoduo::layout::column({isoduo::layout::verticalText(note, 200)});  // the height is yours, in DIP
note.setWritingMode(isoduo::WritingMode::horizontal);     // changes at run time; the next arrangement follows
note.setVerticalDigits(2);                               // 0-3 (default 3); anything else is Status::invalidValue
ui.semantics().perform({"about.note"}, isoduo::Verb::setWritingMode, isoduo::WritingMode::vertical);  // same checks, same Status
```

- **Size.** The height comes from `layout::verticalText(label, height)`; characters fill a column to that height, then continue in the next column to the left, and a line break (`\n`) starts a new column. The width is the number of columns times the column width (the line height of the text). `verticalText(label, 0)` never wraps.
- **Too many columns.** When the columns are wider than the space the layout offers, the label scrolls sideways: it starts at the right edge (the start of the text), the wheel (also with Shift) moves toward the end of the text, the horizontal wheel and the bar's thumb move both ways, and a scrolling label takes focus, where Left and Right (and Home and End) scroll it. Nothing is cut off beyond reach.
- **Characters** follow UAX #50 (data in `src/vertical_orientation_data.inc`, source and version in `THIRD_PARTY_NOTICES.txt`): CJK, full-width letters and emoji stand upright; Latin words and sentences, single letters and runs of four or more digits turn 90 degrees clockwise; two to three half-width digits (the limit set by `verticalDigits`) are set side by side in one cell, squeezed to the cell width; one digit stands upright.
- **Punctuation** uses the Taiwan placements: the full-width comma, period, enumeration comma, semicolon, colon, exclamation and question marks sit in the middle of the cell, drawn from the horizontal glyph (the font's vertical alternates differ between weights); quotes and brackets face up and down (the font's vertical form, else a quarter turn); dashes and ellipses are centered lines over two cells; middle dots sit in the middle of the cell. Mainland China and Japanese placements, avoiding punctuation at the start or end of a column, and underline-style marks are not provided.
- **Accessibility.** The name is the label text in reading order, the bounding box is the drawn box; no text pattern is added.
- **Alignment and spacing.** The label's `textAlign`, `lineSpacing` and `paragraphSpacing` apply to vertical text too, read in one place (`verticalParams` in `src/vertical.hpp`): left, center and right place each column at the top, middle or bottom of the label's height; line spacing multiplies the distance between columns; paragraph spacing (DIP) is added between the last column of one paragraph and the first of the next. The defaults (left, 1.0, 0) are top, 1.0 and 0.

## Desktop support

A running `Ui` can have one host at a time. While a `Desktop` owns it, another
`Desktop::create` or `runDesktop` returns `Status::busy`. An environmental
startup failure releases the `Ui` immediately so the application can retry with
different settings. After ordinary closure or destruction of an unrun desktop,
a new desktop can host the same components with their values, focus and page
selection preserved.

A stopped `Ui` retains its first `stopReason()` and discards queued semantic
notifications and posted work. The desktop delivers the stop diagnostic while
the window is live, then closes it and returns `Status::failed` with the reason
in `RunResult::stop`. Both the result and the `Ui` share ownership of the same
immutable reason. The result's reason remains available after the `Ui` is
destroyed. The stopped `Ui` rejects new desktop hosts and subsequent
operations with `Status::failed`. Create a new `Ui` to start again.

Use `Frame::hit` as a checked query. A successful value borrows a placement from the
frame, and a miss reports `Status::notFound`. Scrolling and selection queries carry
true when there was a change and false when no action was taken. Check the status
before reading that value. Typed `Frame::find` borrows a placement without copying the
handle. `EditSession::visible()` returns a checked copy of the text with preedit
applied. `Desktop::capabilities()` borrows the most recently recorded renderer
capabilities from the desktop. Copy them explicitly to retain a snapshot across rebuilds.

`Diagnostics::create()` returns an owning query. `record`, `recordFailure` and
`save` return results. `load` returns a checked query whose value contains the
verified prefix and an `incomplete` flag for damaged or truncated data.

Run the desktop stop and retained-layout CTests in Release on Windows, in a
GNOME Wayland session, and in an Xfce/X11 session, with OpenGL and Vulkan.
After building, run these cases from each session.

```sh
ctest --test-dir <build-dir> --output-on-failure -R "^(public_core_contract|desktop_(stop_admission|ui_stop|layout_))"
```

The settings demo has no way to trigger a terminal framework failure or supply
an invalid page. The stop tests check owner-thread diagnostics, teardown and
post admission. The layout tests check the initially blank page and retained
hit testing and painting until the page supplies a valid layout.

Run the callback and platform boundary cases from the same native sessions.
The application callback cases check page construction, posted work, close
requests and renderer failure. The dedicated native cases exercise window
event dispatch, accessibility and OpenGL debug callbacks. These tests inject
failures at their named boundaries. The settings demo supports ordinary
input and accessibility.

```sh
# Windows
ctest --test-dir <build-dir> --output-on-failure -R "^(desktop_(application_exception_|window_procedure_error_|uia_worker_error_|opengl_debug_error_)|uia_provider_error$)"
# GNOME Wayland and Xfce/X11
ctest --test-dir <build-dir> --output-on-failure -R "^desktop_(application_exception_|event_dispatch_error_|opengl_debug_error_|atspi_handler_failure$)"
```

Run `layout`, `components`, `diagnostics` and `serialized_contract` for the
frame input, clipboard callback and export contracts. Run `clipboard_contract`
and `host_native` on Windows. On Wayland and X11, start
`<build-dir>/isoduo_linux_desktop_input` and use Ctrl+G to sample state
after native input. Start `<build-dir>/isoduo_linux_clipboard_native plain`
alongside a clipboard peer and check the recorded text after copying and
pasting. The demo exercises ordinary input and export. The core tests also
cover throwing clipboard callbacks and a failing output stream.

The settings demo includes navigation, persistence, history, diagnostics and accessibility support; see its [README](examples/settings_demo/README.md).

The Windows, Wayland and X11 hosts support OpenGL 3.3 (default) and Vulkan 1.3. The Windows host exposes a UI Automation provider.
The edit form and settings demo accept `--render-backend opengl|vulkan`. Vulkan requires a system loader,
dynamic rendering, synchronization2, and a device that can present an RGBA8 or BGRA8 UNORM swapchain to the window.
Verify Vulkan presentation on Windows, GNOME Wayland and Xfce/X11. Resize and cover the window, minimize
and restore it, and confirm that drawing resumes at the new size. Run the renderer recovery tests on each
host to check device loss, rebuilding and the first recovered frame. The demos open one desktop.
[The multi-desktop test](tests/multi_desktop.cpp) exercises concurrent desktops and recovery in one
while the other continues rendering.

Applications can handle an unavailable Vulkan backend explicitly and retry with the same Ui:

```cpp
isoduo::DesktopConfig config;
config.renderBackend = isoduo::RenderBackendKind::vulkan;
auto result = isoduo::Desktop::create(ui, appearance, page, scroll, config);
if (result.failure && (result.failure->kind == isoduo::StartupFailureKind::renderBackendUnavailable ||
                       result.failure->kind == isoduo::StartupFailureKind::contextVersion)) {
    config.renderBackend = isoduo::RenderBackendKind::openGL;
    result = isoduo::Desktop::create(ui, appearance, page, scroll, config);
}
```

MCP and full grapheme and RTL support remain outside v1; see the form documentation for text and IME boundaries. Third-party sources are listed in [third_party/SOURCES.md](third_party/SOURCES.md); licenses are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Drawing areas

A drawing area is a passive image. Give it an accessible label and a positive height in
`layout::drawingArea`. Coordinates and radii are in device-independent pixels. The drawing
callback records commands that the framework retains and replays. Call `requestRedraw()`
when your data changes. Read colors from `env.palette()` to follow the active theme. A
hard-coded color stays the same when the theme changes.

These excerpts come from `drawingBars()` in the [public core contract](examples/consumer/main.cpp).
Its `expect` helper checks each registration. The captured widths and start time must stay alive
while the callbacks are in use.

```cpp
auto created = Ui::create();
if (!created) return 1;
auto& ui = **created.get();
auto upperResult = ui.addDrawingArea({.id = "upper", .label = u"Upper bar"});
auto lowerResult = ui.addDrawingArea({.id = "lower", .label = u"Lower bar"});
if (!upperResult || !lowerResult) return 1;
auto upper = *upperResult.get();
auto lower = *lowerResult.get();
float upperWidth = 0, lowerWidth = 0;
auto drawBar = [](DrawingAreaHandle area, float& width) {
    return area.onDraw([&width](const DrawingEnvironment& env) {
        return env.roundedRect({0, 0, width, env.size().h}, 2, env.palette().accent, 192);
    });
};
expect(drawBar(upper, upperWidth) && drawBar(lower, lowerWidth), "register both drawings");
```

Both bars use the first delivered frame as their shared start. Each computes its own width
from elapsed time, so a delayed frame still draws the correct progress. This example grows
the bars over 100 ms under `noPreference` and shows the final value immediately under
`reduce` or `off`. Honor platform preferences in application animations (EN 301 549 §11.7).
For moving content that starts automatically, lasts more than five seconds and appears
alongside other content, provide a way to pause, stop or hide it unless the movement is
essential (WCAG 2.2 SC 2.2.2). Place the component for pausing, stopping or hiding the
animation outside the drawing area. For example, use a Pause button that calls
`cancelFrame()` on each animated area.

```cpp
std::optional<std::chrono::steady_clock::time_point> start;
auto animate = [&](DrawingAreaHandle area, float& width) {
    return area.onFrame([&, area](const FrameInfo& frame) {
        if (!start) start = frame.time;
        // Show the final value immediately for reduced or disabled motion.
        width = 100;
        if (frame.motionPreference == MotionPreference::noPreference) {
            float elapsed = std::chrono::duration<float, std::milli>(frame.time - *start).count();
            width = std::min(100.f, elapsed);
        }
        auto redraw = area.requestRedraw();
        if (!redraw || width == 100) return redraw;
        return area.requestFrame();
    });
};
expect(animate(upper, upperWidth) && animate(lower, lowerWidth), "register both animations");
```

In the core-only test, `place()` arranges both areas and `expectBars(width)` checks the
retained size, status and command fields on each. Advancing the simulated clock makes
the intermediate values reproducible.

```cpp
place();
expectBars(0);
expect(upper.requestFrame() && lower.requestFrame(), "start both bars");
expect(bool(ui.simulateFrame(0ms)), "establish the common start");
place();
expectBars(0);
expect(bool(ui.simulateFrame(25ms)), "advance both bars by 25 ms");
place();
expectBars(25);
```

## Motion (animations)

The framework has one internal animation clock (`src/animation.hpp`). A component registers a display property
going from A to B over a duration; the host schedules the next frame only while something is still running, so an
idle UI never repaints. Today only the slider thumb uses it: arrow keys, Home/End, a track click and the release
of a drag slide the thumb over 150 ms (cubic ease-out), turning from the position currently shown when the target
changes mid-way. Values, semantics and UI Automation update at once; only the picture moves. Application code,
`setValue` (semantic or UIA), Ctrl+Z / Ctrl+Y, data-source changes and dragging itself land at once.

- `Ui::motionPreference()` reports `MotionPreference::noPreference`, `reduce`, or `off`. The default
  `Motion::automatic` follows the system. Disabling animations in Windows, GNOME, or Xfce yields `off`.
  GNOME's reduced-motion setting yields `reduce` when animations are enabled. Setting
  `PresentationSettings::motion` to `Motion::off` overrides either system preference.
- With `reduce` or `off`, built-in transitions go straight to their endpoints, including transitions already
  running. Applications can read the effective preference in `DrawingEnvironment::motionPreference()`.
  Each drawing area redraws when the preference changes. Register a callback with
  `Ui::onMotionPreferenceChange` to receive the new effective value. Register again to replace it.
- Register a drawing area's callback with `onFrame` and call `requestFrame()` to schedule it once.
  Every callback in a frame receives the same `FrameInfo::time` and can read the effective motion preference.
  Call `requestRedraw()` when the drawing changes, and `requestFrame()` again to continue the animation.
  The host retains requests while the area is outside the viewport, the window is hidden, or the renderer is unavailable.
- `Ui::animating()` and `SemanticTree::animating()` include both running transitions and runnable frame requests.
  Before comparing screenshots, cancel continuous requests with `cancelFrame()` or advance a core-only UI with `simulateFrame`.
- A minimized, cloaked or fully covered window jumps running transitions to their end and draws nothing for them.
  "Fully covered" is best effort: one visible opaque window above ours that spans the whole client area.
- In a core-only test, arrange the UI, call `ui.simulateFrame(std::chrono::milliseconds(16))`, then arrange
  again to see the changes requested by callbacks. The first simulated frame starts the shared timeline for
  built-in transitions. Use `simulateSystemMotion` to vary the preference. An attached Desktop supplies both.
- Run the `drawing_area` and `animation` CTests for the core behavior. Run `drawing_frames_opengl` and
  `drawing_frames_vulkan` on Windows, GNOME Wayland and Xfce X11 for native pacing, visibility and idle checks.
  On Windows, run `drawing_area_pixels_opengl` and `drawing_area_pixels_vulkan` for pixel comparisons, and
  `uia_drawing_image_web` and `uia_drawing_image_material` for the accessible image.
  The Windows `drawing_area_recovery_opengl` and `drawing_area_recovery_vulkan` tests inject presentation failures.

## Palette overrides

An application can change individual colors of the built-in appearances without writing an appearance of its own. `Ui::setPaletteOverrides` takes one list for the whole UI environment; each entry names an appearance (`Appearance::name()`), a theme variant, a palette role and a value. Colors that the list does not mention keep their built-in value, and a variant that is not listed is untouched (overriding light never changes dark).

```cpp
auto green = isoduo::Color{20, 110, 50};
auto result = ui.setPaletteOverrides({
    {std::string(isoduo::webAppearance().name()), isoduo::ThemeVariant::light(), "accent", green},
    {std::string(isoduo::webAppearance().name()), isoduo::ThemeVariant::light(), "scrim_alpha", 140},
});
```

- Roles are the names in `Palette` (`isoduo::paletteRoles()`: `background`, `panel`, `surface`, `text`, `muted`, `border`, `outline`, `accent`, `on_accent`, `selection`, `error`, `scrim`, `hover`, `focus`, plus `scrim_alpha` and `hover_alpha` with an `int` value 0-255). A color added to `Palette` later becomes overridable without further changes.
- `outline` is the edge that identifies a component (text field box or underline, dropdown box, checkbox box, radio circle, slider track, scrollbar thumb, and a progress track that shows no value text); disabled components draw it with `border` instead. `border` stays the light color for decorative lines (button edge, list divider, tooltip edge).
- `focus` is the focus ring's color. `Palette::focus` is an `std::optional<Color>`: empty (the default, and the built-in palettes) means "the accent", so the ring follows a replaced `accent` for every appearance, built-in or custom, even one that assigns `accent` after building its palette; setting `focus` (in a custom palette, or by overriding the `focus` role) pins the ring to its own color. Read the ring color with `Palette::focusColor()`; `Ui::effectivePalette` always returns `focus` set.
- The list is replaced as a whole and takes effect on the next frame; `setPaletteOverrides({})` restores the built-in colors. Overrides apply only to the built-in appearances whose module is linked; a custom `Appearance` is never affected.
- Each affected appearance and variant is checked against WCAG contrast (`text` on `background`, `panel`, `surface` and `selection`, `muted` and `error` on `surface`, `on_accent` on `accent`: 4.5:1; `accent` and `outline` on `surface`, `outline` on `background` and `panel`, and `focus` (the focus ring) on `surface`, `background` and `panel`: 3:1; `outline` is also checked on those three surfaces with the hover overlay laid over them; `border` is only a decorative divider and is not checked). Any failure, an unknown appearance, variant or role, a value of the wrong kind, an alpha role outside 0-255 or a repeated entry returns `Status::invalidValue` with a message naming the pair and its ratio, and the previous list stays active. `isoduo::checkPaletteContrast(palette)` runs the same rules so an application can pre-check a palette.
- `Ui::paletteOverrides()` reads the list; `Ui::effectivePalette(appearance, variant)` and `SemanticTree::effectivePalette()` (read-only; the Desktop host binds its appearance, a core-only host checks the `Result` from `Ui::bindAppearance`) report the colors that actually paint.

## Pointer hover

Buttons, checkboxes, radio options, dropdowns (body and open options), list rows, tabs, navigation items, sliders and text fields change while the pointer rests on them. Item-based components change one item at a time; on a slider the thumb marks the hover wherever the pointer is on it. The change is an overlay of `Palette::hover` at `Palette::hoverAlpha` (Material-inspired: the text color at 4% in light, where 8% would leave the muted field label on the hovered surface at 4.22:1, and at 8% in dark; Minimal Web: 6% black in light, 8% white in dark; the values are proposals). It appears and disappears at once, is added on top of selected and focused items, and does not change the cursor shape.

- Nothing hovers for a disabled component or item, behind an open modal dialog (components inside the dialog hover as usual), or from touch and pen input. While a slider, a scrollbar thumb or a text selection is dragged the hover stays on it; the release looks at the pointer again. Leaving the client area, losing activation and opening a dialog clear the hover. Scrolling and reflow (text size, density, appearance, components added or removed) re-evaluate the last real pointer position at once.
- `PresentationSettings::hover` (`Hover::on` by default, `Hover::off`) switches the overlay for every source through `Ui::setPresentation`. Tooltips keep following the pointer with the switch off.
- `Ui::hover()` reports the hovered component (and item). `Ui::simulateHover(handle, item)` acts exactly like the real mouse resting there (overlay, tooltip delay, the exclusions above; `Status::disabled`, `blockedByModal`, `notFound`, `busy` while a drag holds the hover); the next real mouse move takes over, and `Ui::clearSimulatedHover()` ends it. `SemanticTree::hover()` and `perform(ref, Verb::hover)` are the same entries by id and item value. UI Automation does not report hover.
- Paint code asks `ComponentPaint::hovered()` / `hovered(item)` and draws through `ComponentPaint::hover(rect, radius)` (`PaintRole::hover`); a custom component type follows the same two calls.
## Focus indicator

The focus indicator is one closed rounded ring in the palette's `focus` color (by default the accent), drawn inside the
focused component's edge so it takes no room and a scroll area cannot clip it. It frames the whole component; in a
component made of rows it frames the row that has the focus: the selected option of a radio group (the first usable one
while none is selected), the candidate row of a list, the candidate tab (the selected tab keeps its underline inside the
ring), the selected row of a navigation list; a slider is framed around its title and track, a text field around its whole
box, a scrolling or vertical label around its viewport. A component with an error uses the `error` color; unfocused, it
keeps its thin error frame. Every component keeps a ring's thickness of room around what the ring frames, whether or
not it is focused, so focus never moves anything.

Focus indicators are drawn only while the
user is working with the keyboard, like `:focus-visible` in browsers. Any key without Ctrl or Alt turns them on
(a modifier on its own, and the F10 that only closes an open menu, change nothing);
a pointer press anywhere in the window, with either mouse button, turns them off. Moving focus from code (`focus()`, semantic
operations, UI Automation `SetFocus`) never changes this state, and semantics and UIA always report the real
focus. Editable text fields always draw the indicator while focused (unless the mode is `never`). A focused slider also
enlarges its thumb.

* `PresentationSettings::focusIndicator` is `FocusIndicatorMode::automatic` (default), `always` or `never`; switch it
  with `Ui::setPresentation`. `never` draws no focus indicator on any component (editable text fields included) and the
  slider thumb does not grow; the text caret is not a focus indicator and still draws, and `focused`, UIA's
  `HasKeyboardFocus` and the focus events are untouched. `never` also wins over the Windows setting below.
* `PresentationSettings::focusRingWidth` (DIP, 2-6) and `focusRingRadius` (DIP, 0-32) are empty by default: the
  appearance's own 3 DIP and the component's own corner radius (Web 6, Material 16; a radius larger than half the
  ring's shorter side makes a capsule). A value outside the range makes `setPresentation` return `invalidValue` and
  apply nothing, like a text size outside 12-28. A new value takes effect on the next frame and the layout reflows once
  (the room around the ring follows the thickness). The ring color is the palette role `focus`, see "Palette overrides".
* Windows "Always underline access keys and show keyboard focus" (`SPI_GETKEYBOARDCUES`) forces the indicator
  on, and a change takes effect without restarting.
* `Ui::focusIndicatorVisible()` reports whether indicators are being drawn right now. Tooltips (C11) use the
  same state: a pointer-focused source shows its tooltip only after the next key press.

## Presentation verification

The presentation matrix runs in `edit_form` with fake measurement and in
`presentation_matrix_native` with shaped Windows text. Sizes are in DIP; each
is converted to physical pixels at the requested scale. Both use the same
component inventory and drivers. Native comparison uses the CPU reference and
GPU backend; failures save CPU, GPU and difference images.

Run `ctest --test-dir <build-dir> --output-on-failure -R ^renderer_fault_sweep_`
to verify renderer startup, painting, and explicit recovery through the
desktop API with the OpenGL and Vulkan backends. The demo cannot inject those
faults. Run the sweep on Win32 with the hardware driver and lavapipe, and in
GNOME Wayland and Xfce/Xorg sessions with lavapipe on Linux. The Linux driver
also accepts `wayland` or `x11` in place of `auto` to select a session explicitly.
Use a Debug build with Khronos validation installed for the Vulkan API misuse row.

Run `ctest --test-dir <build-dir> --output-on-failure -R '^(desktop_renderer_internal_|desktop_vulkan_stop_teardown|desktop_stop_cleanup_termination$)'`
on Win32 and in native GNOME Wayland and Xfce/Xorg sessions. These Release tests
inject exceptions before and during startup, during rebuild, and after the first
presented frame in display-list creation and renderer drawing. An internal
startup error returns `Status::failed` with no `StartupFailure` and leaves its
reason available on `Ui`. With a live window, the stop diagnostic precedes
window closure. The Vulkan subprocess also checks termination on a secondary
diagnostic enqueue failure during UI stop, alongside ordinary teardown and
device-loss controls. The demo cannot inject these failures.

The Windows CTests `desktop_timers_opengl` and `desktop_timers_vulkan` check that window timers (tooltips, drag
scrolling and the retry of a deferred frame) still run while an animation keeps the window painting. They also check
that a second window of the same thread is still painted while the other keeps repainting, under both `pump()` and
`run()`. They open real windows, so run them on an interactive desktop without other window tests. A skip of
`desktop_timers_vulkan` means that no suitable Vulkan 1.3 renderer started, so nothing was checked for Vulkan. Only
the Vulkan run covers the deferred frame, with an injected timeout.

```sh
ctest --test-dir <build-dir> --output-on-failure -R "^desktop_timers_"
```

The Windows CTest `clipboard_contract` exercises native clipboard formats in a
private window station. It requires Windows Secondary Logon to start the local
worker and fails if it cannot establish isolation. The `serialized_contract`
test checks the same rich-text wire round trip without Windows.

Run `ctest --test-dir <build-dir> --output-on-failure -R "^(public_api_failure(_allocation)?[.].*|subscription_termination|desktop_stop_admission_.*)$"`
for the helper exception contracts. A core-only build exercises helper faults and subscription cleanup.
A desktop build adds font catalog faults and custom appearance repaint tests on both renderers. Run the
desktop cases on Windows and in native GNOME Wayland and Xfce/Xorg sessions. The demos exercise successful
appearance and font resolution. The CTests inject allocation failures and throwing callbacks.
The `public_api_failure_allocation` cases run in Debug and Release. To reproduce
one case, use its exact CTest name:

```sh
ctest --test-dir <build-dir> --output-on-failure -R "^public_api_failure_allocation[.]Layout_builder_allocation_failure$"
```

Use `ctest --test-dir <build-dir> -N` to list the names discovered for the
configured platform.

## Verify read connections

`field_connection` exercises early and stale notifications, semantic capture, nested replacement, in-flight reads
and writes, and cleanup through public handles. It covers both label connection forms, progress and all field kinds.
`list_page` checks the focus candidate and the next keyboard action after reconnection. `removals`,
`public_api_failure` and `subscription_termination` cover removal and failure cleanup.
`public_core_contract` compiles and runs the core consumer. `component_registry` compiles the ownership checks,
and `include_boundary` checks the component modules' include paths.

## Rerun the button test

Component, registry, handle, removal, snapshot, option, semantic, field
connection and application callback cases are individually discoverable under
the CTest `primary_core` label, alongside the AC06 GoogleMock button pilot.
The [case crosswalk](tests/component_case_inventory.tsv) maps the legacy names.
After building a core preset, select the button alone or run the archive check
from a committed Release checkout. Substitute the corresponding Windows or GCC
preset as needed.

```sh
ctest --preset linux-clang-release-core -R '^Button[.]buttonActivatesOncePerPress$' --no-tests=error --output-junit button.xml
ctest --preset linux-clang-release-core -R '^button_archive$' --no-tests=error --verbose
```

`button_archive` uses `git archive HEAD` in a separate build directory. It
checks the [pinned archive](third_party/SOURCES.md#test-only-sources), then
builds, installs and runs a consumer with `ISODUO_BUILD_TESTS=OFF` and the
archive removed. With tests enabled again, it deliberately expects two
activations in the extracted test, checks that the first result fails the CI
verdict, and reruns the original case. Linux Clang CI retains the primary
JUnit report and both fixture reports (`negative.xml` and `rerun.xml`).
Unpacked sources need neither Git nor downloads to build and run the pilot.

To compare migration costs, use the same compiler, configuration, cache policy
and parallelism at both revisions. Prebuild Core and both appearances. Time
building `isoduo_components_tests` before migration and both
`isoduo_components_tests` and `isoduo_button_tests` after it, including the
first GoogleMock build. Compare repeated CTest runs of `^components$` before
and `^(components[.]|Button[.]buttonActivatesOncePerPress$)` after. Keep timing
records outside the repository.

## Headless component benchmarks

Configure a Release core build with `-DISODUO_BUILD_BENCHMARKS=ON` and build
`isoduo_component_benchmark` and `isoduo_component_benchmark_allocations`.
Both executables use the same headless workloads. The allocation variant counts
scalar C++ `new` calls and requested bytes on the workload thread. It excludes
aligned allocations and allocations made directly through the C allocator.

Run each executable with `--benchmark_min_time=1x --benchmark_repetitions=6`
and `--benchmark_out_format=json --benchmark_out=<scratch-path>`, using a different
output file for each executable. Keep both JSON files outside the checkout.
Reports include source revision and dirty state from configuration, compiler,
configuration, instrumentation mode, workload, tree size and per-repetition
results. Reconfigure after switching revisions. Compare matching benchmark
names and configurations using `real_time`. That manually timed interval covers
the workload operation and its in-loop assertions. An unreported warmup primes
the runtime, and per-iteration setup and teardown stay outside the interval.

The screen workloads use 320 x 240 and 1280 x 720 viewports with 100 and
1,000 components. Existing lifecycle workloads also cover 10,000 components. They cover arrangement after scrolling or
resizing, successful hits, clipped misses, and draw-list geometry.
The scroll case changes a viewport offset through the frame input interface
before running the current layout implementation. The draw case measures the
desktop hosts' draw list generation, including text shaping with a font from
the repository and glyph command recording. Rasterization and GPU submission
are outside it.

Run CTest with `-R '^component_benchmark_(compare|report)$'` in the enabled
build. Completed operations, repeatable allocation counts and the per-workload
limits in `tests/component_benchmark_limits.cmake` are required. Controls
execute an extra hit query and add extra paint, and both must fail their count
checks.

The Linux Clang core job retains the raw reports and a comparison table. For
each screen workload and instrumentation mode, the first three repetitions establish
a same-run baseline and the last three provide a second sample. The table
reports medians, observed ranges, and deltas. The raw reports retain individual
durations and standard deviations. A slowdown is flagged when the ranges do
not overlap and the median increase exceeds their combined widths.

To compare independently saved reports, run
`cmake -DBASELINE=<saved-json> -DCANDIDATE=<new-json> -P tests/compare_component_benchmark_reports.cmake`.
Pass `-DOUTPUT=<scratch-path>` to retain the comparison. An enabled build
accepts a trusted directory of baseline screen reports through
`ISODUO_BENCHMARK_BASELINE_DIR`.

In CI, a successful push to `main` saves its screen reports in the Actions
cache. Later Linux Clang core runs restore the newest entry with the same
compiler, configuration, build flags, machine class, CPU model, core count and
cache sizes.
Pull requests only read it. The job summary and the artifact show each delta
with the baseline's revision. A missing, evicted, incompatible or damaged
baseline is reported as `no comparable baseline` and does not fail the build.
Saved inputs are checked for clean source identity, build, host,
configuration, instrumentation, workload, completed operations and sampling
compatibility.
The host is the default comparison scope. Set `ISODUO_BENCHMARK_MACHINE_CLASS`
only for equivalent machines. The CPU model and reported CPU/cache topology
must still match. Comparable pairs
report both revisions, sample ranges and median deltas.

For cross-revision comparisons, use clean builds with the same platform,
runner class, compiler version, configuration, workload, timing unit,
iteration count, and instrumentation mode. Collect repeated same-revision
pairs across independent runs to estimate the noise floor for each workload.
Confirm a suspected slowdown on comparable reruns before enabling a timing
gate. Timing classifications remain advisory. The workload reports measure
application operations. CI feedback-time targets measure how soon contributors
receive test results.

## Continuous integration

Core starts Linux, Render, Windows builds and static analysis in parallel for
opened, reopened and updated pull requests. The same request includes Release
archive checks when the comparison touches archive inputs. The optional UIA
trial runs separately. Pushes to `main` and tags keep the separate Core,
Render, Linux and UIA trial workflows. Other branches get CI through a PR.

Apply `ci:full` to request fresh full checks of a PR and its subsequent
commits. For a separate full run, select **Actions → Core → Run workflow**
and choose the ref. The manual result identifies the tested SHA and leaves
the PR verdict and release process unchanged.

The [verification plan and job inventory](cmake/ci/Feedback.md) describe
the six groups, the installed package handoff and how to measure each run.

The `identifier_naming`, `empty_catch`, `exception_escape` and
`cpp_diagnostics` CTests run up to four parallel shards each. See the
[C++ diagnostic policy](cmake/ci/CppDiagnostics.md) for the enabled rules and
fixtures. Set the Actions repository variable or local environment
variable `ISODUO_ANALYSIS_SHARDS` to 1 through 4 to change the limit. Use 1 for a
serial comparison. An explicit CMake cache value takes precedence. Each shard
uses the configuration's compile database. The catch-site inventory still checks
the entire repository once per `empty_catch` run.

The Actions summary lists each shard result. Download the job's analysis or
evidence artifact for the numbered source lists, results and each category's
`Testing/Temporary/LastTest.log`. Locally these are in `analysis/` under the
build directory. A missing or unsuccessful shard fails the category.

## Releasing

A release is source only: the zip and tar.gz GitHub attaches to it. Its tag is `v` followed by
`project(Isoduo VERSION ...)` in `CMakeLists.txt`, the same version `find_package(Isoduo X.Y)` checks.

1. Wait until `Core`, `Render` and `Linux` pass on the `main` commit to release. No version bump is needed first: step 5
   bumps the patch after each release, and a PR that breaks source compatibility bumps the minor version itself
   (`CODING_STANDARDS.md`). The first release is 0.4.0.
2. On the Actions page, open **Release** and press **Run workflow** on `main`. The workflow refuses with a reason
   if the version is not three numbers, its tag or release already exists, or `Core`, `Render` or `Linux` has not passed.
   Otherwise it builds GitHub's source archive of the commit, which has no `.git`: on Windows, the Release core with
   its tests and then the full build; on Ubuntu, the `linux-clang-release-core` workflow. When both pass, it creates a draft
   release, which only people with write access can see.
   The same run starts two Windows stress trials, clipboard and UI Automation. Until they are promoted, their results do
   not decide the draft and the draft does not wait for them. See the
   [release stress gate](docs/release-stress-gate.md).
3. Complete real-machine verification on the draft commit before publishing. If a check fails, delete the draft.
4. Update the draft summary, keep the commit and merged PRs, and press **Publish release**.
5. Open a PR that bumps the patch of
   `project(Isoduo VERSION ...)`, for example 0.4.0 to 0.4.1, so that the framework version on `main` no longer matches
   a published release.

## Using Isoduo from another CMake project

Isoduo ships as static libraries built from source, with no ABI guarantee. Rebuild your application when updating Isoduo. In an x64 Visual Studio developer environment, install both configurations into one prefix:

```powershell
cmake --workflow --preset windows-clang-cl-release
cmake --install build/Release --prefix C:\sdk\Isoduo
cmake --workflow --preset windows-clang-cl-debug
cmake --install build/Debug --prefix C:\sdk\Isoduo
```

Then in your project:

```cmake
cmake_minimum_required(VERSION 3.25)
project(StationApp LANGUAGES CXX)
find_package(Isoduo 0.5 REQUIRED COMPONENTS Desktop AppearanceWeb)
add_executable(station_app main.cpp)
target_link_libraries(station_app PRIVATE Isoduo::Desktop Isoduo::AppearanceWeb)
install(FILES "${Isoduo_THIRD_PARTY_NOTICES_FILE}" DESTINATION .)
```

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\sdk\Isoduo
cmake --build build
```

Requirements are Windows 10 22H2 or Windows 11 23H2 or later, x64, CMake 3.25, and a C++20 or newer compiler: clang-cl or Visual Studio 2022 MSVC with a toolset at least as new as the one used to build Isoduo. The default runtime is `/MD` (`/MDd` in Debug); consumer and framework runtime settings must match. Isoduo itself builds with clang-cl and Ninja.

Windows Debug builds with either compiler use `_ITERATOR_DEBUG_LEVEL=0` so that
allocation failure can be reported even when constructing an empty result.
The Isoduo CMake targets propagate this setting to C++ consumers. When linking
manually, compile your code with the same setting. Rebuild existing Windows
Debug applications and any linked C++ libraries built with checked iterators,
including any separately built HarfBuzz. The bundled HarfBuzz is built with
the matching setting. Install the rebuilt Debug libraries into a fresh prefix
with the matching Release build if you use both configurations. Use the Debug
package with the default Debug CRT. Release and Linux keep their existing settings.

Request the components you use: `Core`, `AppearanceWeb`, `AppearanceMaterial`, `Desktop`, and `Diagnostics`. Each appearance and Desktop automatically imports Core. Desktop includes the Windows host, OpenGL, text, UI Automation, FreeType and HarfBuzz. Diagnostics is available in a full desktop build. Without `COMPONENTS`, only Core is imported. All public headers are installed regardless of the selected component; using a Desktop or Diagnostics API requires linking its corresponding target. Draw lists and the rendering backend are internal.

If you link Desktop, credit FreeType in your product documentation: show `isoduo::thirdPartyNotices()` in an About box or ship `THIRD_PARTY_NOTICES.txt`. The framework license is available as `Isoduo_LICENSE_FILE`. Source archives and headers are vendored under `third_party/` and verified by SHA256 at configure time; no network access or package manager is required to build.

### Headless application tests

Configure the Isoduo build with `-DISODUO_BUILD_TESTING=ON` and install it normally.
This option defaults to OFF and works with `ISODUO_BUILD_TESTS=OFF` and
`ISODUO_BUILD_DESKTOP=OFF`. In an application test project, use
`find_package(Isoduo REQUIRED COMPONENTS Testing)` and link `Isoduo::Testing`.
The module uses `Isoduo::Core` and works with any assertion library or with
plain C++. Use `node({id})` to look up a component or
`node({ownerId, OptionValue{value}})` to look up an option by its stable value.
`findAll` and `findOne` accept optional role and exact name filters.
`findAll` returns an empty collection when nothing matches. `findOne` reports
`notFound` for zero matches and `invalidValue` for multiple matches.
Pass a snapshot from the same UI to `perform` with the desired semantic verb.
The semantic tree applies the action's normal admission rules and rejects
snapshots of removed or replaced instances.

For GoogleTest, include `<isoduo/testing_gtest.hpp>` and link your test to
`Isoduo::Testing` and `GTest::gtest` from your application's GoogleTest setup.
The adapter returns GoogleTest assertion results, so use `EXPECT_TRUE` for
nonfatal checks and `ASSERT_TRUE` for fatal checks.

```cpp
using namespace isoduo::testing;
EXPECT_TRUE(hasName(session, {"save"}, u"Save"));
EXPECT_TRUE(hasText(session, {"display_name"}, u"Ada"));
ASSERT_TRUE(isVisible(session, u"Save"));
EXPECT_TRUE(isEnabled(session, u"Save", false));
```

`hasText` compares a node's value: what a text field holds, what a label shows
or what a dropdown has selected. `hasName` compares its semantic name, which is
how you check a button caption. Both take a node reference. State checks resolve
one exact semantic name and compare its snapshot flag to the expected boolean.
A missing or ambiguous target fails even when the expected state is false.

The [standalone sample](examples/headless_testing) can be configured
with `-DCMAKE_PREFIX_PATH=<install-prefix> -DCMAKE_BUILD_TYPE=Release`, built,
and run with CTest.

`isoduo::TestingSession::create()` owns a new UI on the calling thread.
`TestingSession::borrow(ui)` uses the application's existing UI on its owner thread.
Both return a query containing a unique session on success. Reuse the same
page composition with the UI returned by `session->ui()`. Access and destroy
the session on the UI thread. Destroying an owning session destroys the UI.
Destroying a borrowed session detaches while the application keeps its UI and
components. Keep pointers obtained from the session only while both the session
and UI are alive. A stopped UI returns `Status::failed`, an expired borrow
returns `Status::notFound`, and access from another thread returns
`Status::wrongThread`. Use the existing public handles and semantic tree for
actions and queries.

For timing tests, call `session->advanceTime(0ms)` to enable the virtual
timeline before starting a transition or tooltip visit. Advancing by a
nonnegative duration services due tooltip timers without delivering frame
callbacks. Request a callback with
`DrawingAreaHandle::requestFrame()` and deliver it with `session->runFrame()`.
Equal frame times are valid, and a callback that requests another frame runs
again only on a subsequent frame. Use the usual layout and drawing entry
points to observe pending redraws.

`session->runUntilIdle(maxFrames, frameInterval)` starts at the current time
and advances by the positive interval between steps. If a runnable frame or
tooltip deadline remains after the budget, it returns `Status::busy` with a
frame limit diagnostic.
Requests for areas outside the current layout wait until those areas are
visible. A UI with a desktop host continues to use the host's timeline.

`TestingSession::createWithClipboard(substitute)` gives a session-owned UI its
own clipboard. The substitute is installed while the session performs a
semantic action, routes pointer or keyboard input, or runs the timeline, so
application handlers reached that way use it too. It is removed when the call
returns. Calls made directly on the UI or its handles have no clipboard. This
session never connects the system clipboard. A borrowed UI keeps the clipboard
it already has. For a UI with a desktop host, that is the system clipboard.

#### Synthetic scenario traces

`TestingTrace` is an opt-in journal in `Isoduo::Testing`. A fixture records
its operation requests, result statuses, service responses and checkpoints
using the versioned event and token enums. Record inputs before calling the
session and outcomes after it returns. Record a delivery inside the existing
fixture callback. Use the results and snapshots the fixture already checks.
Session calls and ordinary applications do not record events.

Your own scenario declares its aliases with `applicationTraceFixture(n)` and
`applicationTraceToken(n)`, where `n` is below `traceAliasCount`. The trace
holds only those numbers. Keep what each one stands for in your test code, along
with the synthetic values it uses. An alias token may be used with any event
except `advance`, `frame` and `frameDelivered`, which use the `clock` token.
Replay reports `unavailableInput` for an unknown fixture or token number and for
an alias token that the supplied steps do not declare. The
[replay sample](examples/headless_testing/replay.cpp) records a sign-up form,
replays it and reports the first divergence of a changed build.

Version 1 starts from a fresh fixture at virtual tick zero. The settings
recipes construct a default Settings Demo, borrow its UI, set `general.name`
to the synthetic draft or a blank, and invoke `app.save`. The save substitute
accepts or denies the write according to the recipe. The editor recipe creates
the session-owned editor and drawing area with the Web appearance, fixed
measurement, and a 320 × 240 physical-pixel viewport at scale 1. Its clipboard
substitute returns the fixture paste token when the scripted shortcut requests
it. The frame callback records delivery after the fixture advances by 16 ms.
See the [settings fixture](tests/testing_trace.cpp) and
[editor fixture](tests/package/headless_consumer/pointer.cpp) for setup and
checkpoint definitions.

Each line records the zero-based sequence, elapsed virtual milliseconds,
event, fixture token, status and two event-specific boolean flags. A click's
flags indicate a hit on the requested target and capture. Settings checkpoints
record dirty and modal-blocked state for Save, and open and focused state for
the error dialog. The trace holds at most 64 events and 60,000 milliseconds.
Exceeding either limit preserves the prefix and marks it incomplete.
Use `unavailable` when an input has no equivalent fixture token. Raw text,
clipboard values, paths, semantic labels and diagnostic strings are outside
the format. Native input, IME, real clipboard, external I/O and wall-clock
activity are outside the fixture recipes.

Version 1 accepts a `service` record only between a request (`setValue`,
`invoke`, `keyDown`, `keyUp` or `frame`) and its outcome. A service call made
during a `click` or `text` input is therefore outside version 1. The journal
still records and encodes it, but `replayTrace` returns
`TraceReplayStatus::malformed` for such a journal and does not create the fixture.

The Linux Clang core job associates the settings denial sidecar with its
`testing_trace` result in `first.xml`. The core report summary lists the
sidecar filename and completeness only when the first result contains the
matching run marker. Otherwise it states why the trace is unavailable, without
changing the case verdict. Diagnostic retries leave that sidecar and first
verdict in place. Keep run artifacts in the report directory outside Git.

#### Replay a synthetic scenario

`replayTrace` in `Isoduo::Testing` reads the version 1 payload from
`TestingTrace::encode()`. That function returns an empty string when encoding
fails. The application supplies the recipe and supported
step sequence, plus a factory that builds a fresh compatible scenario at
virtual tick zero. The recipe includes the fixture's initial state, viewport,
appearance and measurement where applicable. The factory reports incompatible
setup by returning an empty driver.

The replay driver maps aliases to synthetic values and public testing calls.
It observes actual statuses, checkpoints and frame delivery times. Application
service substitutes request the next recorded response from the replay
context at the point of the call. Use local synthetic responses and return a
safe failure when the context rejects a service request. Keep callbacks
synchronous and finish the current public call before the driver returns.

Replay validates the complete payload and scenario sequence before creating the
fixture. It admits at most 4,096 bytes, 64 records and 60 seconds of virtual
time. Incomplete and unsupported journals, unavailable tokens and setup
mismatches have separate admission information from a reproduced application
failure. A rejected time advance has no reproducible argument in version 1.
The first divergence reports the zero-based sequence and safe expected and
actual observations where available. No subsequent replay command runs.

In an `ISODUO_BUILD_TESTING=ON` build with tests enabled, reproduce the Settings
Demo denial case with the core report's downloaded `testing_trace.txt`:

```sh
cmake --build <build> --target isoduo_replay_reproduce
<build>/isoduo_replay_reproduce <path-to-testing_trace.txt>
```

Multi-configuration builds place the program in a configuration subdirectory. It
fails with a reason if the path is missing or the trace does not reproduce. The
primary core tests separately replay built-in passing, denied and editor traces.
To keep a failure as a regression case, copy its payload into a test beside the
[replay suite](tests/testing_replay.cpp) with the matching steps and expected result.

For a regression where the first mismatch is the Save checkpoint's dirty
flag, create a fresh Settings Demo with its substitute returning a denial.
Borrow its UI with `TestingSession`, set `general.name` to a valid synthetic
draft, and invoke `app.save`. Assert that the substitute receives one save
and `Demo::isDirty()` stays true. Keep the expected behavior independent of
the captured observation. A generator could draft calls for known tokens, but
it cannot recover redacted inputs, construct an unknown application fixture,
infer service policy, or decide the correct assertion. Replay and the
regression example require no generator.

## Updating third-party dependencies

1. Replace the relevant vendored archive or Khronos header under `third_party/`, retaining the exact upstream bytes. Review the new source and license files, including any added or changed license obligations.
2. Update version, commit, URL, SHA256 and, where applicable, license-file and credit metadata in `cmake/ThirdPartyManifest.cmake`; update the matching human-readable entries in `third_party/SOURCES.md`. Preserve the binary attributes in `.gitattributes`.
3. Configure a build with the updated manifest, then regenerate the checked-in notices:

   ```powershell
   cmake --build build/Release --target update_third_party_notices
   ctest --test-dir build/Release -R third_party_notices --output-on-failure
   ```

4. Review `THIRD_PARTY_NOTICES.txt`, rebuild and run the full tests and installed-package verification. Commit the vendored files, manifest, source descriptions and regenerated notices together. CI-only tools and example-only dependencies do not belong in the shipped notices.
