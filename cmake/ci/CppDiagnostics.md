# C++ diagnostics

`cpp_diagnostics` runs the promoted clang-tidy rules together in one additional
pass over first-party translation units. It uses the same compilation database,
header filter, shard results, Actions summaries and comparison reports as
`identifier_naming`. The database covers `src`, `include`, `tests` and
`examples`, with vendored translation units excluded. Generated and external
sources are outside that inventory. Vendored include directories under the
first-party roots use system includes.

## Required rules

| Rule | Required by | What it rejects, and a false positive |
| --- | --- | --- |
| `readability-identifier-naming` | `identifier_naming` | Names outside `CODING_STANDARDS.md`. Foreign spellings are listed as exceptions in `.clang-tidy`. False positive: a method which must be called `push_back` to satisfy a standard container interface is reported. |
| `bugprone-empty-catch` | `empty_catch` | Empty exception handlers. False positive: a handler is reported although the variable set before the `try` block already records the failure and a comment in the handler says so. |
| `bugprone-exception-escape` | `exception_escape`, `src` and `include` only | Exceptions leaving functions which must not throw. False positive: a `noexcept` function which calls `parse(false)` is reported although `parse` throws only for `true`. |
| `bugprone-undefined-memory-manipulation` | `cpp_diagnostics` | Raw memory operations on non-trivially-copyable objects. False positive: `memcpy` between two objects of a class whose user-written copy constructor only copies its one `int` is reported, although the bytes copied are the whole value. |
| `cppcoreguidelines-slicing` | `cpp_diagnostics` | Derived-to-base copies which discard state or virtual behavior. False positive: returning `Style` from a `CachedStyle : Style` whose extra member is a cache is reported, although dropping the cache is the intent. |

All five false-positive examples were reproduced with each tool version below. The
source tree has no findings for the last two rules. The `cpp_diagnostics`
fixture exercises a violating and a compliant form of both.

There are no rule suppressions for the required checks. If an exceptional case
requires one, restrict it to the diagnostic's rule and line and explain why the
operation is safe or intentional there.

The Linux Clang and GCC core and desktop analysis jobs and the Windows Clang-CL
and MSVC core analysis jobs require these categories. The Windows Release
desktop Render job includes `cpp_diagnostics` under its existing
remaining-analysis result (`exception_checks` in the verification plan). Windows
Debug rendering retains its existing desktop naming selection.

After configuring a supported Ninja preset and generating the same inputs as
its analysis job, run:

```sh
ctest --test-dir <build-dir> --no-tests=error --output-on-failure -R '^cpp_diagnostics'
```

The fixture uses the configured compiler's command-line mode. It requires both
diagnostics to appear as errors in the comparison report, and it verifies that
one missing shard result fails even when the other shard passed. The two rules
share a single parse per compile command, and this category has no clang-query
phase.

## Evaluation of the other rules

The evaluation covers every check in the `bugprone-*`, `performance-*`,
`portability-*` and `cppcoreguidelines-*` groups. A rule is promoted only when it
finds a real defect, has no unexplained false positive on the tree and needs no
broad suppression. The required rules above were adopted before this evaluation,
as guards for a tree without findings, so they are not measured against it. A
rule without findings has not yet shown a benefit for this code, while a required
rule costs analysis time in every job. It stays advisory until it finds a real
defect.

**Result: no further rule is promoted.** No finding reviewed in product code
showed a behavior defect. The nearest were three unused local variables, two of
them in product code. They had no runtime effect and were removed.

Decisions:

- **Required**: a CTest category fails on a finding.
- **Advisory**: not run by CI. It can be run by hand with
  `clang-tidy -p <build-dir> "--checks=-*,<rule>" <file>`.
- **Reject**: not worth enabling here, for the reason given in the row.

### Method

| | First tool version | Second tool version |
| --- | --- | --- |
| clang-tidy | 21.1.8 | 22.1.8 |
| Compilation database | Linux Clang Release with desktop | Windows clang-cl Release with desktop |
| Findings collected on | all first-party translation units | `src`, `examples` and the tests which only Windows builds |
| Cost compared on | the files under `src` | the files under `src` |

Both runs used the check options in `.clang-tidy`, a header filter for
`include`, `src`, `tests` and `examples`, and excluded `third_party`. Each file
was analyzed with all four groups and `readability-identifier-naming` enabled
together.

Relative cost places a rule by its share of clang-tidy's CPU time, taken from
`--enable-check-profile` as the median of three runs. The higher share of the
two versions decides, and a rule which only one version has is placed by that
version alone:

- **High**: 2% or more.
- **Medium**: 0.5% or more, and less than 2%.
- **Low**: less than 0.5%.

Limits of these bands:

- The profiler times AST matching. Work done in preprocessor callbacks is not
  attributed to a rule, and such rules show `Not reported`.
- They order the rules by cost and do not predict the time of a CI job. A rule
  run in a CI pass of its own also pays for parsing every file.
- The bands were not measured on hosted runners, and no hosted step reports time
  per rule. The hosted time of the pass is the `cpp_diagnostics` CTest time in
  the log of each analysis job: the `Static analysis / <preset>` CTest step,
  `Run static analysis checks` on Linux desktop and `Run remaining desktop
  static analysis` in Render.

Findings are unique file, line and column positions from both versions
together. "Product" is `src` and `include`. The classification of a rule with
many findings rests on a sample of its sites, so it does not show that every
site is safe.

### Rules

| Check | Applies to | Findings (product / tests and examples) | Classification and example | Relative cost | Decision |
| --- | --- | --- | --- | --- | --- |
| `bugprone-argument-comment` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-assert-side-effect` | Not used: no `assert` | 0 / 0 | No findings, so no example from this repository. | Medium | Reject: not applicable |
| `bugprone-assignment-in-if-condition` | Conditions | 5 / 2 | Accepted: the font loader chains acquire-and-test calls in one condition (`src/fonts.cpp`). | Medium | Advisory |
| `bugprone-bad-signal-to-kill-thread` | Linux process and signal code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-bitwise-pointer-cast` | Pointer code | 1 / 1 | Accepted: Xlib declares one callback type for differently shaped preedit callbacks (`src/linux_x11_ime.cpp`). | Low | Advisory |
| `bugprone-bool-pointer-implicit-conversion` | Pointer code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-branch-clone` | First-party C++ | 6 / 1 | Accepted: ordered placement fallbacks reach the same side for different reasons (`src/layout.cpp`). | Low | Advisory |
| `bugprone-capturing-this-in-member-variable` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-casting-through-void` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-chained-comparison` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-command-processor` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-compare-pointer-to-member-virtual-function` | Class hierarchies | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-copy-constructor-init` | Constructors | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-copy-constructor-mutates-argument` | Constructors | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-crtp-constructor-accessibility` | Constructors | 0 / 1 | Accepted: a test-only CRTP base has its one intended derived class (`tests/uia_client_helpers.hpp`). | Low | Advisory |
| `bugprone-dangling-handle` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-default-operator-new-on-overaligned-type` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-derived-method-shadowing-base-method` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-dynamic-static-initializers` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-easily-swappable-parameters` | First-party C++ | 65 / 36 | Accepted: adjacent same-typed parameters such as operation name and component ID (`src/component_context.hpp`). A design heuristic, not a swapped call. | Medium | Reject: needs signature churn or suppressions |
| `bugprone-empty-catch` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Required |
| `bugprone-exception-copy-constructor-throws` | Exception paths | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-exception-escape` | Exception paths | 0 / 17 | Accepted: all findings are in test `main` functions and fixture destructors, where termination fails the test. The required check covers `src` and `include`, which are clean. | Low | Required for `src` and `include` |
| `bugprone-float-loop-counter` | Loops | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-fold-init-type` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-forward-declaration-namespace` | Forwarding templates | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-forwarding-reference-overload` | Forwarding templates | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-implicit-widening-of-multiplication-result` | First-party C++ | 5 / 6 | Accepted: small compile-time products such as `16 * 1024 * 1024` (`src/linux_clipboard.hpp`) cannot overflow. | Medium | Advisory |
| `bugprone-inaccurate-erase` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-inc-dec-in-conditions` | First-party C++ | 2 / 4 | False positive: the increment and the later reads in one surrogate-pair condition are sequenced by the short-circuit operator (`src/core.cpp`). | Medium | Advisory |
| `bugprone-incorrect-enable-if` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-incorrect-enable-shared-from-this` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-incorrect-roundings` | First-party C++ | 0 / 1 | Accepted: a test rounds a positive scale with `+ 0.5f` (`tests/layout.cpp`). | Low | Advisory |
| `bugprone-infinite-loop` | Loops | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-integer-division` | First-party C++ | 1 / 1 | Accepted: `numeric_limits<int>::max() / 4` is a headroom bound, truncation intended (`src/components/drawing_area.cpp`). | Low | Advisory |
| `bugprone-invalid-enum-default-initialization` | Enumerations | 6 / 0 | Accepted: Vulkan structures are zeroed and then filled (`src/renderer_vulkan_present.hpp`). | Low | Advisory |
| `bugprone-lambda-function-name` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-macro-parentheses` | Macros | 0 / 2 | False positive: macro arguments used as a member name or type cannot be parenthesized (`tests/handles.cpp`). | Not reported | Advisory |
| `bugprone-macro-repeated-side-effects` | Macros | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-misleading-setter-of-reference` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-misplaced-operator-in-strlen-in-alloc` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-misplaced-pointer-arithmetic-in-alloc` | Pointer code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-misplaced-widening-cast` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-move-forwarding-reference` | Move operations | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-multi-level-implicit-pointer-conversion` | Pointer code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-multiple-new-in-one-expression` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-multiple-statement-macro` | Macros | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-narrowing-conversions` | First-party C++ | 109 / 72 | Accepted: bounded pixel and count conversions such as `color.r / 255.f` and child counts passed to GLib. | Medium | Reject: needs casts or suppressions at many sites |
| `bugprone-no-escape` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-non-zero-enum-to-bool-conversion` | Enumerations | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-nondeterministic-pointer-iteration-order` | Pointer code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-not-null-terminated-result` | C string calls | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-optional-value-conversion` | First-party C++ | 5 / 5 | Accepted: `std::move(*handle)` unwraps a value that was just checked (`src/core.cpp`). | Medium | Advisory |
| `bugprone-parent-virtual-call` | Class hierarchies | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-pointer-arithmetic-on-polymorphic-object` | Pointer code | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-posix-return` | POSIX calls in Linux sources and tests | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-random-generator-seed` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-raw-memory-call-on-non-trivial-type` | Raw memory | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-redundant-branch-condition` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-reserved-identifier` | First-party C++ | 4 / 0 | Accepted: forward declarations must use GLib's own `_GMainContext` tag names (`src/linux_preferences.hpp`). | High | Advisory |
| `bugprone-return-const-ref-from-parameter` | First-party C++ | 1 / 0 | False positive: callers of `adaptationOr` pass references to static adaptations (`src/appearance_adaptation.hpp`). | Low | Advisory |
| `bugprone-shared-ptr-array-mismatch` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-signal-handler` | Linux process and signal code | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-signed-char-misuse` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-sizeof-container` | Size calculations | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-sizeof-expression` | Size calculations | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-spuriously-wake-up-functions` | Condition variable waits | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-standalone-empty` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | High | Advisory |
| `bugprone-std-namespace-modification` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-string-constructor` | String handling | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-string-integer-assignment` | String handling | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-string-literal-with-embedded-nul` | String handling | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-stringview-nullptr` | String handling | 0 / 0 | No findings, so no example from this repository. | High | Advisory |
| `bugprone-suspicious-enum-usage` | Enumerations | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-suspicious-include` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Not reported | Advisory |
| `bugprone-suspicious-memory-comparison` | Raw memory | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-suspicious-memset-usage` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-suspicious-missing-comma` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-suspicious-realloc-usage` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-suspicious-semicolon` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-suspicious-string-compare` | String handling | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-suspicious-stringview-data-usage` | String handling | 2 / 0 | False positive: the length is compared and passed with `data()` (`src/linux_preferences.cpp`). | Low | Advisory |
| `bugprone-swapped-arguments` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-switch-missing-default-case` | First-party C++ | 3 / 5 | Accepted: window-system event switches ignore other events (`src/linux_x11.cpp`). | Low | Advisory |
| `bugprone-tagged-union-member-count` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-terminating-continue` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-throw-keyword-missing` | Exception paths | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-throwing-static-initialization` | Exception paths | 4 / 6 | Accepted: built-in appearance registrations run at static initialization by design (`src/appearance_web.cpp`). | Low | Advisory |
| `bugprone-too-small-loop-variable` | Loops | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unchecked-optional-access` | First-party C++ | 103 / 1070 | False positive: the guarantee is in another function, for example `createContext` is only called after `caret_` is set (`src/linux_x11_ime.cpp`). Examples use `.value()`, which throws. | High | Reject: invariants across functions would need suppressions |
| `bugprone-unchecked-string-to-number-conversion` | String handling | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-undefined-memory-manipulation` | Raw memory | 0 / 0 | No findings, so no example from this repository. | Low | Required |
| `bugprone-undelegated-constructor` | Constructors | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unhandled-exception-at-new` | Exception paths | 1 / 0 | False positive: `new Ui` runs inside `publicOperation`, which catches (`src/core.cpp`). | Low | Advisory |
| `bugprone-unhandled-self-assignment` | Assignment operators | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unintended-char-ostream-output` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unique-ptr-array-mismatch` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unsafe-functions` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `bugprone-unused-local-non-trivial-variable` | First-party C++ | 0 / 0 | The evaluation found three unused locals without a behavior effect. They were removed. | Low | Advisory |
| `bugprone-unused-raii` | First-party C++ | 0 / 1 | False positive: `std::ofstream("authority");` creates an empty file on purpose (`tests/linux_virtual_session.cpp`). | Medium | Advisory |
| `bugprone-unused-return-value` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `bugprone-use-after-move` | Move operations | 0 / 0 | No findings, so no example from this repository. | High | Advisory |
| `bugprone-virtual-near-miss` | Class hierarchies | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `cppcoreguidelines-avoid-c-arrays` | First-party C++ | 42 / 164 | Accepted: small fixed local tables and C API buffers (`src/components/text_field.cpp`). | Medium | Reject: style, many sites |
| `cppcoreguidelines-avoid-capturing-lambda-coroutines` | Not used: no coroutines in the repository | 0 / 0 | No findings, so no example from this repository. | Low | Reject: not applicable |
| `cppcoreguidelines-avoid-const-or-ref-data-members` | First-party C++ | 91 / 55 | Accepted: short-lived view objects hold references (`src/appearance_calls.hpp`). | Low | Reject: contradicts the design |
| `cppcoreguidelines-avoid-do-while` | First-party C++ | 1 / 5 | Accepted: an `EINTR` retry loop (`examples/settings_demo/settings_store_linux.cpp`). | Low | Reject: style |
| `cppcoreguidelines-avoid-goto` | Not used: no `goto` | 0 / 0 | No findings, so no example from this repository. | Low | Reject: not applicable |
| `cppcoreguidelines-avoid-magic-numbers` | First-party C++ | 814 / 5680 | Accepted: layout metrics and test expectations such as `d(14)` (`src/appearance_material.cpp`). | Low | Reject: style, many sites |
| `cppcoreguidelines-avoid-non-const-global-variables` | First-party C++ | 4 / 50 | Accepted: registration list heads and a source sequence counter (`src/adaptation_registration.hpp`). | Low | Advisory |
| `cppcoreguidelines-avoid-reference-coroutine-parameters` | Not used: no coroutines in the repository | 0 / 0 | No findings, so no example from this repository. | Low | Reject: not applicable |
| `cppcoreguidelines-c-copy-assignment-signature` | Assignment operators | 0 / 0 | Alias of `misc-unconventional-assign-operator`. No findings. | Medium | Reject: alias |
| `cppcoreguidelines-explicit-virtual-functions` | Class hierarchies | 0 / 0 | Alias of `modernize-use-override`. No findings. | Low | Reject: alias |
| `cppcoreguidelines-init-variables` | First-party C++ | 25 / 27 | False positive: assigned before use on every path, for example by `std::exchange` under a lock (`src/diagnostic_queue.cpp`). | Medium | Reject: asks for dummy initializers |
| `cppcoreguidelines-interfaces-global-init` | First-party C++ | 1 / 0 | Accepted: a listener table of lambdas is constant data (`src/linux_wayland.cpp`). | Low | Advisory |
| `cppcoreguidelines-macro-to-enum` | Macros | 0 / 0 | Alias of `modernize-macro-to-enum`. No findings. | High | Reject: alias |
| `cppcoreguidelines-macro-usage` | Macros | 5 / 4 | Accepted: macros that build D-Bus introspection strings (`src/linux_accessibility_protocol.hpp`). | Not reported | Advisory |
| `cppcoreguidelines-misleading-capture-default-by-value` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `cppcoreguidelines-missing-std-forward` | Forwarding templates | 38 / 5 | Accepted: a callable taken by forwarding reference is invoked as an lvalue (`src/application_callback.hpp`). | Low | Advisory |
| `cppcoreguidelines-narrowing-conversions` | First-party C++ | 109 / 72 | Alias of `bugprone-narrowing-conversions`; same findings. | Medium | Reject: alias |
| `cppcoreguidelines-no-malloc` | First-party C++ | 0 / 4 | Accepted: a benchmark replaces `operator new` to count allocations (`tests/component_workloads.cpp`). | Low | Advisory |
| `cppcoreguidelines-no-suspend-with-lock` | Threaded code | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `cppcoreguidelines-noexcept-destructor` | First-party C++ | 0 / 0 | Alias of `performance-noexcept-destructor`. No findings. | Low | Reject: alias |
| `cppcoreguidelines-noexcept-move-operations` | Move operations | 1 / 1 | Accepted: a test type counts moves (`tests/components.cpp`). | Low | Advisory |
| `cppcoreguidelines-noexcept-swap` | First-party C++ | 0 / 0 | Alias of `performance-noexcept-swap`. No findings. | Low | Reject: alias |
| `cppcoreguidelines-non-private-member-variables-in-classes` | First-party C++ | 52 / 72 | Accepted: internal record-like classes with public fields (`src/component_context.hpp`). | Low | Reject: style |
| `cppcoreguidelines-owning-memory` | Raw memory | 11 / 46 | Accepted: COM out-parameters and GLib destroy callbacks own the allocation (`src/uia_provider.cpp`). No `gsl::owner` is used. | Medium | Reject: needs `gsl::owner` annotations |
| `cppcoreguidelines-prefer-member-initializer` | First-party C++ | 5 / 7 | Accepted: the assigned value needs earlier statements or a runtime call (`src/linux_wayland.cpp`). | Low | Advisory |
| `cppcoreguidelines-pro-bounds-array-to-pointer-decay` | Pointer code | 72 / 358 | Accepted: arrays passed to C functions such as `snprintf` (`src/core.cpp`). | Medium | Reject: platform C APIs |
| `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` | First-party C++ | 349 / 175 | Accepted: indexes bounded by the loop, `items[i]` (`src/components/dropdown.cpp`). | Low | Reject: needs `.at()` or suppressions at many sites |
| `cppcoreguidelines-pro-bounds-constant-array-index` | First-party C++ | 26 / 27 | False positive: `digits[c >> 4]` is in range for an unsigned char (`src/diagnostics.cpp`). | Low | Reject: asks for `gsl::at` |
| `cppcoreguidelines-pro-bounds-pointer-arithmetic` | Pointer code | 69 / 225 | Accepted: parsing and pixel rows inside checked bounds (`src/diagnostics.cpp`). | Low | Reject: style, many sites |
| `cppcoreguidelines-pro-type-const-cast` | First-party C++ | 1 / 0 | Accepted: a type-erased step stores the object as `void*` (`src/component_context.hpp`). | Low | Advisory |
| `cppcoreguidelines-pro-type-cstyle-cast` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `cppcoreguidelines-pro-type-member-init` | First-party C++ | 13 / 32 | Accepted: aggregates whose creators set every field, such as `FrameInfo` (`src/drawing.cpp`). | Medium | Advisory |
| `cppcoreguidelines-pro-type-reinterpret-cast` | First-party C++ | 63 / 65 | Accepted: Win32, GLib and Vulkan boundaries require it (`src/linux_fonts.cpp`). | Low | Reject: platform APIs |
| `cppcoreguidelines-pro-type-static-cast-downcast` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `cppcoreguidelines-pro-type-union-access` | First-party C++ | 66 / 72 | Accepted: X11 and Win32 event structures are unions (`src/linux_x11.cpp`). | Low | Reject: platform APIs |
| `cppcoreguidelines-pro-type-vararg` | First-party C++ | 96 / 60 | Accepted: GLib, Xlib and `snprintf` are variadic (`src/core.cpp`). | Medium | Reject: platform APIs |
| `cppcoreguidelines-rvalue-reference-param-not-moved` | Move operations | 3 / 6 | Accepted: the callee consumes parts of the argument or only binds it (`src/layout.cpp`). | Low | Advisory |
| `cppcoreguidelines-slicing` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Required |
| `cppcoreguidelines-special-member-functions` | First-party C++ | 95 / 29 | Accepted: polymorphic bases that declare only a destructor (`src/adaptation_registration.hpp`). No double release found. | Low | Reject: needs declarations at many sites |
| `cppcoreguidelines-use-default-member-init` | First-party C++ | 0 / 1 | Accepted: one test fixture pointer (`tests/edit_form.cpp`). | Low | Advisory |
| `cppcoreguidelines-use-enum-class` | Enumerations | 4 / 0 | Accepted: protocol constants converted to D-Bus integers (`src/linux_accessibility_protocol.hpp`). | Low | Advisory |
| `cppcoreguidelines-virtual-class-destructor` | Class hierarchies | 1 / 1 | Accepted: reference-counted COM classes are released through `IUnknown`, not deleted through this type (`src/uia_provider.cpp`). | Low | Advisory |
| `performance-avoid-endl` | First-party C++ | 0 / 60 | Accepted: test hosts flush so the driving process can read each line (`tests/linux_accessibility_host.cpp`). | Low | Advisory |
| `performance-enum-size` | Enumerations | 59 / 67 | Accepted: default `int` enumerations, including public ones (`include/isoduo`). No measured memory concern. | Low | Reject: changes public type layout for no shown gain |
| `performance-faster-string-find` | String handling | 0 / 1 | Accepted: one single-character search in a test (`tests/layout.cpp`). | Low | Advisory |
| `performance-for-range-copy` | First-party C++ | 0 / 15 | Accepted: copies of small handles in examples and tests (`examples/settings_demo/settings_demo.cpp`). | Low | Advisory |
| `performance-implicit-conversion-in-loop` | Loops | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-inefficient-algorithm` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-inefficient-string-concatenation` | String handling | 1 / 0 | Accepted: one label prefix (`src/components/tabs.cpp`). | Low | Advisory |
| `performance-inefficient-vector-operation` | First-party C++ | 2 / 33 | Accepted: short menu and test lists (`src/context_menu.cpp`). | Low | Advisory |
| `performance-move-const-arg` | Move operations | 10 / 1 | Accepted: `std::move` calls with no effect, on a trivially copyable type or into a `const&` parameter (`src/component_calls.cpp`, `src/desktop_host.cpp`). | Medium | Advisory |
| `performance-move-constructor-init` | Move operations | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-no-automatic-move` | Move operations | 7 / 17 | Accepted: a `const` result returned through a converting constructor copies (`src/components/list.cpp`). A suggested move can change which overload runs. | Low | Advisory |
| `performance-no-int-to-ptr` | First-party C++ | 8 / 10 | Accepted: Win32 passes pointers in `LPARAM` (`src/desktop_host.cpp`). | Low | Advisory |
| `performance-noexcept-destructor` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-noexcept-move-constructor` | Move operations | 1 / 1 | Accepted: a test type counts moves (`tests/components.cpp`). | Low | Advisory |
| `performance-noexcept-swap` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-trivially-destructible` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Low | Advisory |
| `performance-type-promotion-in-math-fn` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `performance-unnecessary-copy-initialization` | First-party C++ | 11 / 3 | False positive: the copy is deliberate because a callback may change the referenced object (`src/components/radio_group.cpp`). Applying the fix could leave a dangling reference. | Medium | Reject: the suggested fix is unsafe here |
| `performance-unnecessary-value-param` | First-party C++ | 41 / 280 | Accepted: public handle functions take `OptionValue` by value (`src/components/list.cpp`). | Medium | Reject: would change public signatures |
| `portability-avoid-pragma-once` | First-party C++ | 83 / 59 | Accepted: the headers use `#pragma once`, which all supported compilers accept. | Not reported | Reject: project convention |
| `portability-restrict-system-includes` | Not used: no include allow-list is configured, so the check does nothing | 0 / 0 | No findings, so no example from this repository. | Not reported | Reject: not applicable |
| `portability-simd-intrinsics` | Not used: no SIMD intrinsics | 0 / 0 | No findings, so no example from this repository. | Medium | Reject: not applicable |
| `portability-std-allocator-const` | First-party C++ | 0 / 0 | No findings, so no example from this repository. | Medium | Advisory |
| `portability-template-virtual-member-function` | Class hierarchies | 1 / 0 | Accepted: the template is instantiated and compiled by every supported compiler (`src/field_connection.hpp`). | Low | Advisory |

For timing comparisons of a CI category, use the same preset, revision, tool
version and shard count, and compare the per-category CTest times and
translation-unit counts in the logs.
