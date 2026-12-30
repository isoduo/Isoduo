# Comparing headless component workloads

The original UI foundation is `da91afe8c6227ad41dd0e83f9d4bb3880e1544ae`.
Use `8c5ac1bf86904cd6c1817420743b50247020327a` for a runnable baseline.
That commit adds only the workload, its CTest checks and test registration
to the original revision. Use the same workload driver on the candidate
with its revision-specific read assertion described below.
Compare the same compiler and version, standard library, architecture,
Release preset, allocator instrumentation and machine under similar load.

## Collect a series

In each clean checkout, configure a separate, fresh build directory.
For example, from an x64 Visual Studio developer prompt with Ninja and
clang-cl, set `OUT` to an absolute directory outside the repository and run

```bat
cmake --preset windows-clang-cl-release-core -B "%OUT%"
cmake --build "%OUT%" --target isoduo_component_workloads
ctest --test-dir "%OUT%" --no-tests=error --output-on-failure -R "^component_workload"
"%OUT%\isoduo_component_workloads.exe" 100
"%OUT%\isoduo_component_workloads.exe" 1000
"%OUT%\isoduo_component_workloads.exe" 10000
```

On Linux use `linux-clang-release-core` or `linux-gcc-release-core` and
run the executable without the `.exe` suffix. No desktop or GPU is needed.
Keep the build's `source-revision.txt` (check the commit and `dirty=false`),
compiler and library versions, configuration, commands and output together
outside Git. A build from an archive needs its source pin recorded separately.

Run the three executable commands in that order five times, one fresh
process per size. Save each invocation separately with its repetition number.
The first line identifies the compiler and configuration. The remaining
lines are CSV. Discard incomplete or failed runs from comparisons and
retain them for diagnosis. Each successful run has 17 data rows.

## What a row measures

Each row reports component count, phase, completed work, scalar allocation
calls, requested bytes and elapsed steady-clock nanoseconds. Timings include
the operation's result checks. Output and fixture destruction are outside
the timed intervals.

* `setup` creates the UI, builds descending identifiers and misses and
  reserves handle storage. `create` adds one button per identifier.
  Divide its calls and bytes by the component count. Subtract the baseline
  rates from the candidate rates for additional allocations and bytes per
  instance. The executable counts successful ordinary scalar `operator new`
  requests on this thread, including temporary storage and reallocations.
  This measures allocation traffic. It excludes direct C allocations and
  over-aligned allocation and cannot establish retained or peak memory.
* `traverse` enumerates all root children before layout and checks declaration
  order. `prepareLookups` populates semantic identities. `lookup0`,
  `lookup50` and `lookup100` each issue one semantic query per component,
  with no hits, alternating hits and misses, or all hits. Hits include the
  node snapshot cost. `handles` describes the middle button repeatedly,
  once per component. `remove` removes all buttons in reverse order.
* Each `setup-...` builds a fresh UI with one list and the remaining
  components buttons. `single` selects one item directly. `nested` does
  the same work inside a button command. Both exercise the admission check
  after reading the source, one immediate write and one change notification.
  The `Subscribed` variants attach one semantic subscriber before selection.
  Timing includes dispatch. The subscriber receives one list value change
  and one item selection change. Both revisions read once for selection.
  With a subscriber, the original also reads four times in each of the
  two semantic captures, for nine reads total. The migrated capture
  reuses the list description for its options and reads once per capture,
  for three reads total. Use the original nine-read assertion for the
  baseline and the three-read assertion for the candidate. Both assert
  exactly one read without a subscriber.
  These are end-to-end operations, including command and capture costs.

## Interpret changes

Compare like phases at the same size. Check completed operations, reads,
notifications and allocation counts first. Record the six fewer source
reads per subscribed operation as a change in work when interpreting timing.
CTest repeats the 100-component
case to check allocation counts within one build. For each tenfold increase
it permits up to 12 times the preceding calls plus 16 to accommodate
capacity changes. Release includes the 10,000-component step. Changes to
these checks need an explanation of the work added or removed.

For each baseline phase and size, record the median and range across the
five runs before comparing elapsed time. Use the observed maximum as an
initial warning level for a candidate median. If exceeded, repeat paired
series with the order reversed on an idle machine. Investigate persistent
changes alongside allocation deltas and how the cost scales with size.
Record the explanation with the private results. An isolated slow sample
does not fail a test. Re-establish variation after a toolchain or machine
change.
