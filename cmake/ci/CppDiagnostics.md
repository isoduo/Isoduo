# C++ diagnostics

`cpp_diagnostics` runs the promoted clang-tidy rules together in one additional
pass over first-party translation units. It uses the same compilation database,
header filter, shard results, Actions summaries and comparison reports as
`identifier_naming`. The database covers `src`, `include`, `tests` and
`examples`, with vendored translation units excluded. Generated and external
sources are outside that inventory. Vendored include directories under the
first-party roots use system includes.

| Rule | Decision | Applicability and review cost |
| --- | --- | --- |
| `bugprone-undefined-memory-manipulation` | Required | Rejects raw memory operations on typed non-trivially-copyable objects. The fixture zeros a polymorphic object and accepts the same operation on an integer. The rule uses local AST matches and shares a compiler pass with slicing. A byte buffer should stay byte-typed when the intent is to manipulate storage. |
| `cppcoreguidelines-slicing` | Required | Rejects derived-to-base copies that discard object state or virtual behavior. The fixture copies a derived object to its base and accepts a base reference to the same object. Intentional projections can copy the desired fields explicitly. The rule shares the memory check's compiler pass. |
| `performance-no-automatic-move` | Deferred | A const local returned through a converting constructor can require a copy. If the const overload preserves a shared resource and the rvalue overload transfers it, the suggested change alters behavior. Reviewing the overload contract is necessary before selecting a fix. This check needs an AST pass in isolation and adds no required CI work while deferred. |
| `portability-avoid-pragma-once` | Deferred | Flags ordinary first-party headers such as `include/isoduo/core.hpp`. The supported compilers accept the directive. Enabling the check would require repository-wide header guard churn for portability outside the supported toolchains. This check needs preprocessing in isolation and adds no required CI work while deferred. |

There are no rule suppressions for the promoted checks. If an exceptional
case requires a suppression, restrict it to the diagnostic's rule and line
and explain why the operation is safe or intentional there.

The Linux Clang and GCC core and desktop analysis jobs and the Windows Clang-CL
and MSVC core analysis jobs require the new category. The Windows Release
desktop Render job includes it under its existing remaining-analysis result
(`exception_checks` in the verification plan). Windows Debug rendering retains
its existing desktop naming selection.

After configuring a supported Ninja preset and generating the same inputs as
its analysis job, run:

```sh
ctest --test-dir <build-dir> --no-tests=error --output-on-failure -R '^cpp_diagnostics'
```

The fixture exercises the compliant and violating forms using the configured
compiler's command-line mode. It requires both diagnostics to appear as errors
in the comparison report, and it verifies that one missing shard result fails
even when the other shard passed. For timing comparisons, use the same preset,
revision, tool version and shard count. Compare the per-category CTest times
and translation-unit counts in the logs. The two promoted rules share a single
parse per compile command, and this category has no clang-query phase.
