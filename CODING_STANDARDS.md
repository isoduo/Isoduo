# Coding standards for review

- A property asserted through more than one test seam uses one shared predicate.
- A real-platform test (IME, DPI, clipboard) has a core-seam twin wherever the property is observable without the platform.
- Production changes to layout or the desktop host list which real-platform runs they require.
- If the demo cannot reach a required scenario, state the limit and name the test that covers it.
- Tests should exercise observable behavior through established public or host seams, with independent expected results.
- Preserve user data and make platform failures distinguishable from unsupported or absent functionality.
- Document reproducible verification steps and their limits. Keep run results, logs and screenshots out of the repository.
- While the version is 0.x, a change that breaks source compatibility (application code must change to build again)
  bumps `project(Isoduo VERSION 0.Y.Z)` to `0.(Y+1).0` in the same PR when any `0.Y` version already has a
  published or draft release. `find_package(Isoduo 0.Y)` accepts every `0.Y.z`. A deleted draft does not undo the bump.

## Public names

All Isoduo C++ names across the repository (public headers, implementation, tests, examples, demo and showcase), and
comments referring to them, follow the rules below. A renamed name keeps no alias. The
rules come from the author's glossary (`CONTEXT.md`, not in the repository), but this section is complete without it:
the words public names use are these.

- Terms. A component is one UI element the application creates with a `Ui::addX` function (a button, a text field, a
  list); its component type is its `ComponentKind`. An item is one entry a user can choose: an option of a radio group,
  a dropdown or a list (`OptionItem`, identified by an `OptionValue`), or a context menu's `MenuItem`. A handle is a
  typed reference to one thing that does not keep it alive (`XxxHandle`). A read source is how a component reads the
  application's value and hears that it changed (`Source<T>`); a change record is what a write hands the application:
  the field, the new value and the value it started from (`Change<Field, Value>`); a confirmation group is a set of
  fields one button writes together (`connectConfirmation`).
- Existing patterns. Types are PascalCase; functions, fields, enumerators and constants are camelCase
  (`addRadioGroup`, `readOnly`, `Status::notFound`, `defaultMaxTextLength`, `menuUndo`). Single-word names stay as they
  are (`focus`). Acronyms are ordinary words (`componentId`, `apiMisuse`, `uiEnvironment`). Private members keep their
  trailing underscore (`instances_`). One component type is one word everywhere: its `ComponentKind`
  enumerator, the suffix of its `Ui::addX` function and the prefix of its handle
  (`ComponentKind::radioGroup`, `Ui::addRadioGroup`, `RadioGroupHandle`). A typed reference to one thing is
  `XxxHandle`; what an operation hands back, when it is more than a `Result`, is `XxxResult` (`ConfirmationResult`,
  `CreateResult`, `RunResult`).
- A product name keeps its own capitals after the first letter (`RenderBackendKind::openGL`).
- Boundaries. Semantic property-event strings follow their C++ names (`"readOnly"`, `"numericValue"`). Standard-library
  and foreign API names keep their required spelling. CMake targets, file names, persisted demo `settings.json` keys,
  macros (`ISODUO_OP`), menu command identifiers (`"isoduo.undo"`) and other runtime text are outside the C++ naming rules.
  Built-in menu identifiers reserve `isoduo.*`; serializers emit canonical Isoduo headers,
  with legacy names permitted only in readers and migration fixtures. CTest
  `public_names` checks public header declarations (including the generated version header template); its fixtures
  reject snake_case and exclude comments, literals, `std::` names, macros and private trailing underscores.
  CTest `identifier_naming` uses clang-tidy and the build's compile commands to enforce declaration naming
  in Isoduo translation units and their headers. The Windows and Linux desktop CI builds require clang-tidy.
- A. An enumeration that says which kind of thing something is, is `XxxKind` (`ComponentKind`, `LabelKind`,
  `DiagnosticKind`, `layout::Node::Kind`, `SemanticEventKind`). Kind only classifies a thing: a choice of how something
  behaves is `XxxMode` or `XxxMethod` (`MenuMode`, `FocusIndicatorMode`, `WritingMode`, `JustifyMethod`), and `Density`,
  `Motion` and `Hover` keep their names. The accessibility `Role` is not a kind and keeps its name. `WordSegmentation`,
  `TextAlign`, `DebugContext` and `layout::VerticalForm` predate these rules and have not been reviewed against rule A;
  they are not precedents for new names.
- B. A public name never calls a UI component a control: it is a component (`ComponentConfig`, `layout::component`,
  `layout::Node::Kind::component`), in names and in header comments. The word stays where it means something else:
  Unicode control characters, and the verb ("two handles that control the same thing").
- C. Parameters given once, when something is created, are `XxxConfig` (`ComponentConfig`, `DesktopConfig`); ones that
  can change while it runs are `XxxSettings` (`PresentationSettings`). "Option" only means an item the user can choose
  (`OptionItem`, `OptionValue`, `OptionSnapshot`), never a setting.
- D. The same thing takes the same word. The options of a component are its items: set with `setItems`
  (`DropdownHandle`, `ListHandle`, `ContextMenuHandle`), passed as `items` (`addRadioGroup`, `addDropdown`,
  `addList`), listed as `ComponentSnapshot::items`; a scroll state anchored on one names it `anchorItem`.
  `layout::Placement::options` and `optionStart` keep their names: they hold the bounds of the placed options, and of
  tab and navigation pages, as laid out, not a component's items.
- E. `Field` means a writable field (a text field, checkbox, radio group, slider, dropdown or list); a list writes
  immediately only, and a navigation list is not a field. `TextField` means only the text-field component
  (`ComponentKind::textField`, `Ui::addTextField`, `TextFieldHandle`). Names beginning with `Text` otherwise mean
  general text layout or styling shared by labels and text fields (`TextAlign`, `TextRun`, `TextStyle`, `TextSpan`,
  `TextMeasure`, `TextSegment`). Public header comments use "text field" for that component and "field" for writable
  fields in general. `ConfirmFieldChange` and `ConfirmFieldError` belong to confirmation groups.
- F. A read-only snapshot is `XxxSnapshot`: a struct that describes the whole state of one component, option, menu, menu
  item or semantic tree node at one moment, and is only read back, never passed in (`ComponentSnapshot`,
  `OptionSnapshot`, `MenuSnapshot`, `MenuItemSnapshot`, `NodeSnapshot`). A struct that holds a part of such state, or
  that the application passes in, keeps its own name (`CommonState`, `Placement`, `Frame`, `Palette`, `TextSpan`, `TextFieldScroll`,
  `HoverTarget`, `OptionValue`); so do `describe()`, `SemanticTree`, `NodeRef` and `Ui::semantics()`.

## Failure reporting

Classify a failure by its source and by whether correct application code could have prevented it.

- **Environmental failure.** Even correct application code can encounter an external failure such as a driver reset.
  Return the applicable result value, such as `Status`, `StartupFailure` or `RendererFailure`, and follow the existing
  startup or renderer recovery rules.
- **Usage error.** When application code fails to meet a precondition, return `Status::invalidValue` and emit a diagnostic.
  Validate before changing state so the rejected operation leaves it intact and sends no operation notifications or callbacks.
- **Internal framework error.** Stop the affected UI environment when an Isoduo defect causes a failure.
- **Application code exception.** When application code throws during a framework call into it, report the failure and
  stop only the affected scope if Isoduo can still guarantee correct state. For example, blank the affected custom draw
  area when its read-only draw function throws. If correct state can no longer be guaranteed, stop the UI environment,
  as when a frame callback that can modify the UI throws.

Catch exceptions at these three boundaries on both Windows and Linux.

1. **Framework calls into application code.** Apply the application code exception rules above. For example, a data
   source's `subscribe` failure returns `failed` while the UI environment continues running.
2. **OS and other external entry points into the framework.** Handle failures according to their category. If an
   unexpected exception reaches this boundary without having been handled at the application code boundary, treat
   it as an internal framework error. Return the native failure result where the interface provides one (for example,
   `E_FAIL` for UIA COM or a D-Bus error for AT-SPI). Emit a diagnostic for exceptions caught in UIA worker threads
   or OpenGL debug callbacks. Delegate UI environment stops to the UI thread.
3. **Public functions called by the application.** Catch exceptions inside the function. Convert environmental failures
   to the existing failure result and usage errors to `invalidValue` with a diagnostic. For an internal framework
   error, return `failed` and stop the affected UI environment.

Use `detail::UiState::callApplication` for UI-bound application calls, selecting `Contain`, `Stop` or `StopAndRethrow`.
It delegates to `detail::executeApplication` in `src/application_callback.hpp`. Callers such as the diagnostic queue
use that shared boundary directly with their own exception policy. `tests/catch_sites.cmake` counts the handlers each
product source may have, and CTest `empty_catch` rejects any other.

Use `catch (...)` only at these boundaries or to clean up and rethrow. Prefer RAII for cleanup. A boundary catch
must return a failure result, stop the UI environment or emit a diagnostic. Empty catches are prohibited.

For internal environmental exceptions, use `StartupError` during startup or rebuild and `FrameError` during a
frame. Internal code may use `std::invalid_argument` to propagate a usage error to the public function that
received the argument, which must convert it to `invalidValue`. Treat other exceptions from framework code as
internal framework errors at the boundary. Reuse existing exception types and keep test-only `std::runtime_error`
out of production paths.

Emit diagnostics for usage errors and UI environment stops in every build. Use the existing diagnostic channel and
emit the stop diagnostic before closing windows. If `onDiagnostic` throws, disable that receiver and write a debug
message. Route diagnostics produced while the receiver runs directly to debug output.
