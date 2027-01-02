# CI feedback baseline

Measure one triggering event at a time. Core, Render and Linux are required
in the baseline layout. Include UIA trial to account for its runner time
independently of the required result. The reporter consumes existing Actions
data and can run after the workflows finish or while results are incomplete.

## Grouped runs

On a PR, use `-DREQUIRED_WORKFLOWS=Core`. Linux and Render are reusable
workflows within that run. The optional UIA trial retains its own run.
On main and tags use the default three required workflow names. When gathering
timings, supply only the exact skipped job names confirmed by the event and
plan in `PLANNED_SKIPS`. For example, a PR with no archive revision can omit
`Release archives`. An unexpected skip in a required job prevents success.
Core's `Selection comparison` is advisory and needs no entry in `PLANNED_SKIPS`.
This report measures the jobs supplied to it and does not authorize a merge
or release.

| Group | Work and prerequisites |
| --- | --- |
| Core | Linux Clang Release reports `primary_core` first. All five core presets run the complement of their separate analysis and package groups. |
| Static analysis | Each core preset configures its own compile database. Desktop checks use the generated inputs on their respective runners. Windows Release naming runs with VK02. |
| Windows | The Release desktop runner executes native, focus, clipboard and UIA tests serially. The independent UIA trial is optional. |
| Linux | Clang and GCC build the desktop independently from core. Native event and clipboard checks share each desktop build. |
| Rendering | Linux uses isolated Xvfb sessions. Windows keeps the loader, driver and validation checks in their respective environments. |
| Package and consumer | Installed consumers use their own preset. The combined Windows consumer needs both clang-cl core installations. Applicable PR archives use the head commit. |

Use the Core run ID and attempt together with the repository, PR number,
base, head, tested merge SHA and digest of `verification-plan-<attempt>` to
correlate PR evidence. The caller exposes `plan_digest` and `archive_revision`.
The plan lists check families by `id@configuration`. A family can span many
CTest cases. Match the attempt-specific job and step outcomes and the
numbered shard results under each configuration's `analysis/` directory.
An uploaded plan or package alone proves no test outcome. Rerun all jobs
to reproduce the complete request, including both package producers.

### Request full verification

Maintainers should create the repository label `ci:full` if it is missing.
Apply it to an open PR to start a fresh Core run on the current merge SHA.
Leave it on for subsequent commits. Other label additions skip all jobs
without cancelling verification or reporting the required verdict.
During preview every PR still runs the full inventory.

Core checks its read-only Actions run history for the PR branch before
accepting a verdict. The run title identifies the PR, tested SHA and
request kind. A newer request supersedes older attempts even if it fails.
Removing the label cannot downgrade a request on the same revision.
If a reopened PR still requires full verification, reapply the label.
If history is unavailable or the current request is missing, rerun all
jobs on the latest request after resolving the problem.

For an independent run, choose **Actions → Core → Run workflow** and
select a ref. Inspect **Manual full verification** for the exact SHA and
outcomes. This run has no PR identity. Only **Release** on main selects
candidate checks and can create a draft.

### Verification verdict

Core's **Verification verdict** job runs after every PR dependency, including
failed and skipped jobs. It requires the planning job to succeed, checks the
uploaded plan against its SHA256 and the full inventory, and compares each
mandatory check with this attempt's evidence. Only the archive job may skip,
and only when a successful plan requests no archive source. The independent
UIA trial reports in its own workflow. Render's UIA coverage remains required.
The summary shows proposed omissions alongside actual command outcomes.
Existing CTest skip rules apply inside a command. No skipped command passes
as a required result.

The plan lists each advisory trial, so the verdict table shows it without
requiring it. The default settings, demo interaction, pointer and Axe.Windows
trials run in their own workflows and read "reported separately". Open those
runs for the same revision. The PR04 gallery and PR03 font trials report from
Render, so a missing, skipped, cancelled or stale result appears in the table.

`package_cross_compiler` requires a Windows clang-cl package. The Linux Clang,
Linux GCC and Windows MSVC Release core presets still register the test.
Running `ctest --preset <preset>` directly invokes it and reports a skip.
The grouped package consumer commands in CI exclude it with
`-E '^package_cross_compiler$'` and report no command result for it.
The plan sets both `actual` and `proposed` to false for these exceptions.
The verdict shows `not-applicable` and the comparison lists the exceptions
separately from proposed omissions. Windows clang-cl Debug core, Release
core and Release desktop require the MSVC consumer.

Each producer uploads `verification-results-<attempt>-<producer>/checks.json`.
The report action takes one line per command with the preset, step outcome
and space-separated check IDs. A failing command leaves the full set of
checks it covers unsuccessful. Use its logs to identify the failed cases
before attributing a selection miss. Producers run alongside planning and
share the caller's request ID. The verdict binds the results to the plan
digest after download.

Join `verification-verdict-<attempt>/verdict.json` to the corresponding
plan by repository, PR, base, head, revision, request ID and `plan_digest`.
Check `mode`, `actual` and `archive_revision` before comparing `outcomes`
by `id@configuration`. The `jobs` object records direct dependency results.
Missing fields or evidence cannot establish a complete comparison.
Release dispatch uses the same reporting code with its own plan and
request. That report is advisory and cannot authorize a draft or a merge.
Exercise these decisions with `ctest --test-dir <build> -R '^verification_verdict$' --output-on-failure`.

Only the checked install prefix and its manifest cross runners. The consumer
compares the clean source revision, request, toolchain, platform, build type,
desktop option and file hashes. On the combined runner both clang-cl core
presets generate fresh install rules with `CMAKE_ARCHIVE_OUTPUT_DIRECTORY`
set to the corresponding downloaded `prefix/lib`. CTest installs Debug then
Release into one prefix, checks both payloads survived and relocates the
result for clang-cl and MSVC consumers. To exercise the handoff locally run
the `package_artifact` CTest, which uses disposable installations.

PR archives and manual Release use the same read-only archive workflow.
Its separate plan contains only archive work on PRs. Only Release dispatch
on main runs the candidate path. Both eligibility decisions and the draft
use the dispatch SHA. Candidate-only entries remain fixtures.

Use the full Actions head SHA and event type. Identify the branch, PR or tag
and correlate the runs with the same triggering event. The same commit can
run on multiple refs and in multiple events. Keep data and output in scratch
outside the repository. Collect snapshots with the read-only Actions API:

~~~sh
gh api "repos/isoduo/Isoduo/actions/runs?head_sha=$revision&event=$event&per_page=100" > "$scratch/runs.json"
gh api "repos/isoduo/Isoduo/actions/runs/$run_id/attempts/$attempt/jobs?per_page=100" > "$scratch/$run_id-$attempt.json"
~~~

If a response spans multiple pages, fetch all pages and combine the entries
in the corresponding array while retaining the original job total. Narrow
the workflow runs array to the event being measured, with one active run
per workflow. Fetch the jobs snapshot for each retained run. Use the
attempt-specific run endpoint, `actions/runs/<id>/attempts/<attempt>`,
to measure older attempts. Reruns that execute only failed jobs report their
own job usage. Add the separately measured prior attempts when comparing
the full cost of a revision.

For a push to `main` or a tag, check the Core jobs snapshot against
[`core.yml`](../../.github/workflows/core.yml) at the measured revision.
Linux and Render run separately. Core requests archives only on PRs and
skips `verdict` on pushes. List only these four confirmed omissions.

Actions can skip `verdict` before evaluating its name. Use its exact decoded
`jobs[].name`, preserving line breaks and indentation as in this push example.
If the snapshot shows the plain name, use `verdict_name="Push verification"`.

~~~sh
verdict_name="github.event_name == 'workflow_dispatch' && 'Manual full verification' ||
    github.event_name == 'push' && 'Push verification' ||
    (github.event.action == 'labeled' && github.event.label.name != 'ci:full') && 'Ignored label' ||
    'Verification verdict'"
cmake "-DRUNS_FILE=$scratch/runs.json" "-DJOBS_DIR=$scratch" \
  "-DREVISION=$revision" -DEVENT=push "-DTRIGGERED_AT=$event_time" \
  "-DPLANNED_SKIPS=Linux;Render;Release archives;$verdict_name" \
  -DFINAL_TARGET_SECONDS=2700 -P cmake/ci/ReportFeedback.cmake
~~~

Supply the trigger time as UTC in `YYYY-MM-DDTHH:MM:SSZ` form. If the original
event time is unavailable, use the earliest Actions run creation time for the
event and record that proxy with the result. It omits any delay before Actions
created the run. Keep the same origin when reporting retries.

- The exact core milestone uses Linux Clang Release's `Run primary core tests`
  step. A successful historical `Build and test core` step supplies an upper
  bound because it also includes build and other checks. Compare the
  300-second goal only with the exact milestone. A failed combined step can
  stop before CTest, leaving its core result unavailable.
- Final required time uses the last required job completion once the required
  workflows have terminal outcomes. GitHub can publish the check conclusion
  later. For a different check layout, supply the actual mandatory workflow
  names in the semicolon-separated `REQUIRED_WORKFLOWS` input. Missing jobs,
  cancelled required runs and incomplete job inventories leave the final
  milestone unavailable. Unsuccessful required jobs prevent a success result.
- Queue time uses job creation to start. Workflow startup delay uses run
  creation to start for first attempts. Runner minutes sum job start-to-end
  durations across the supplied active runs, including overlapping jobs and
  optional work. Incomplete observations report the known subtotal. Runtime
  and billed minutes can differ.
- The PR **Selection comparison** summary measures through the required
  verdict while the advisory job is still running. To include that job's
  duration and queue time, fetch the completed attempt and its jobs and
  rerun the reporter. Its duration contributes to total runner usage.
  Its outcome and finish time do not affect the required result.
- Pass superseded run IDs as a semicolon-separated `SUPERSEDED_RUN_IDS` list
  when the event history establishes a replacement. Superseded entries are
  labeled and excluded from the current metrics. Measure their cost
  separately to compare wasted runner time. Attempt numbers above one are
  marked as retried. Supply `CACHE_HIT_RATE` and `CONFIRMED_SELECTION_MISSES`
  when measured, including zero.

Compare equivalent events, change categories, required coverage, runner
configurations and cache conditions. Record the revision, run IDs, attempts,
trigger timestamp source, queue times and unavailable measurements. Compare
cold and warm runs separately. Use the 300-second core goal and choose a
final target of 60 seconds for documentation, 900 for ordinary PRs, 1800 for
major shared-core PRs or 2700 for main. Apply the same measurement rules after
each optimization. Target overruns are observations. The actual Actions
checks determine merge eligibility.

## Compiler output reuse

Linux Clang and GCC Release jobs use ccache for Isoduo C++ targets in the
core and desktop presets, and so does the Linux Clang sanitizer job. The
Linux Debug presets support the same local opt-in. Windows clang-cl and MSVC,
source archive verification and standalone dependency builds retain their
normal build paths.

| Presets | ccache | sccache | Decision |
| --- | --- | --- | --- |
| Linux Clang and GCC | Local storage, no server, per-build stats log | Local storage through a server | Use the distribution's ccache package and a bounded Actions cache. |
| Windows clang-cl and MSVC | Cacheability varies with the driver and flags | Supports embedded debug information with the project's CMP0141 setting | Keep both uncached until tool provisioning and server recovery are covered on Windows. |

To compare either launcher, configure a fresh Release core preset with
`-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` or `=sccache`. Use an isolated cache,
zero its statistics, build `isoduo_perf_tests` twice with `--clean-first`
and run `ctest --test-dir <build> -R '^perf_instrumentation$' --no-tests=error`
after each build. Check the launcher's `--show-stats` for cacheable requests
and hits. The [ccache manual](https://ccache.dev/manual/4.9.1.html) and
[sccache CMake instructions](https://github.com/mozilla/sccache#usage)
describe the storage and launcher options.

For the actual Linux CI path, install ccache and set `ISODUO_COMPILER_CACHE`
to an absolute scratch directory before configuring. Set `CCACHE_STATSLOG`
to a new file outside the cache for each measured build. Run the existing
presets unchanged. Use a fresh build directory and unset
`ISODUO_COMPILER_CACHE` for an uncached comparison. On Actions set the
repository variable `ISODUO_DISABLE_COMPILER_CACHE=true` before a new run
to bypass both transport and compilation caching.

Actions restores only compiler entries by runner platform, architecture,
compiler family and build, either Release core, Release desktop or the
sanitizer configuration. A revision suffix lets newer builds save updated
entries. Separate directories isolate target platform,
compiler version, build type and desktop configuration. ccache checks compiler
content, options and preprocessed input, including changed or newly shadowing
headers. Failed cache launches retry through the original compiler. Compilation
errors still fail the build. Every selected test runs again. The Linux core
`compiler_cache` CTest exercises this path with a private cache and stats log.

Record each job's compiler hit rate from its step summary or
`steps.compiler_cache.outputs.CACHE_HIT_RATE`. Supply the value as
`CACHE_HIT_RATE` to the baseline report, or supply the raw stats log as
`COMPILER_STATS`. Combine jobs by summing hits and cacheable requests before
dividing. An empty log is unavailable. The report shows Linux build step
durations and whole-job runner usage separately. In grouped runs,
`Build Clang core` and `Build GCC core` measure compilation and linking.
Configuration and tests run in separate steps. The historical `Build and
test core` step includes configuration and tests. `Build desktop` includes
configuration. Compare like steps across runs. Keep third-party and tool
cache measurements separate.

## Desktop dependencies

The Linux desktop, Render and UIA jobs use the dependency action. Set
the Actions variable `ISODUO_DISABLE_DEPENDENCY_CACHE` to `true` for a clean
run of those jobs. Release archive builds always use the clean path.
Local presets default to uncached builds. To compare fresh Ninja trees,
set `ISODUO_TEXT_CACHE` in the environment to an absolute directory outside
the checkout, then configure and build the same desktop preset in two
different directories. Use a fresh directory and unset the variable for
the uncached comparison.

The transport key separates runner images, architectures, presets and
build recipes. CMake checks the source pins before accepting a complete
FreeType and HarfBuzz object set. It also checks the actual compilers,
target and configuration, flags, dependency options, generated headers
and object digests. Native targets recreate the libraries, link interfaces
and install exports. An unavailable or damaged entry falls back to a
source build. Only use trusted cache storage. The manifest detects damage
but cannot authenticate a replacement of both the manifest and objects.

`ISODUO_TOOL_CACHE` holds only the Mesa, Vulkan SDK and glslang downloads.
Each installer verifies the working copy against its SHA-256 pin, downloads
a replacement on mismatch and fails if verification still fails. Installation
and selected tests run afresh. Actions cache entries are immutable. Evict
a damaged entry to let the next successful run repopulate it.

Use the job summaries to count verified hits over attempts for the text
pair and each graphics download separately. Count invalid entries as
misses and exclude disabled lookups. Supply those labeled fractions to
`CACHE_HIT_RATE` separately from compiler statistics. The text interval
starts at the configure-time lookup and ends when both archives are
ready and any local cache write finishes. It can overlap other build
work. The tool intervals cover local restore or download and verification.
Each interval reports seconds and runner minutes, excluding Actions cache
transfer. Use the corresponding Actions step and whole-job durations for
transport and overall cost. Do not add overlapping intervals to job usage.

## LLVM core coverage

The Linux LLVM core coverage job configures Clang Release with
`ISODUO_LLVM_COVERAGE=ON` and `ISODUO_INSTALL=OFF`. It runs the existing
`primary_core` cases in parallel and checks each case's profiles against its
executable's build ID before merging. Each case has its own destination in a
fresh run directory. The artifact includes the measured base and head, configuration,
JUnit results, the Git diff, LCOV data and LLVM's line, function and branch
totals. The product scope is tracked C and C++ sources and headers under
`src/` and `include/isoduo/` that have LLVM source maps in that build.

Changed-line coverage divides covered added or edited executable lines by all
added or edited executable lines in the measured diff. Zero applicable lines
produce `not_applicable`. A changed product file without an LLVM source map
produces `unavailable`. A stale build, a failed or skipped required case, or a
case with missing or foreign profile data fails collection in every stage. So
does a diff without the expected `a/` and `b/` prefixes. The collector uses
`git diff-tree`, so personal `diff.*` settings do not change its input.

LLVM records no line data for comments, declarations or code that the
preprocessor removed. In a measured file, the policy reads the source to tell
them apart. A changed code line in an `#if`, `#else` or `#elif` branch is
`unavailable` when no line of that branch, including nested branches, has a
record. This covers Windows-only code in the Linux measurement and debug-only
code such as `#ifndef NDEBUG` blocks in the Release measurement. Under
`enforce`, a change to either fails until a configuration measures it. Comments,
directives and code outside conditional branches without a record stay not
applicable.

The rule has two limits. A compiled branch that holds only declarations is also
`unavailable`. An uninstantiated template outside a conditional branch has no
record and counts as not applicable, so reviewers must check new templates.

The repository variable `ISODUO_COVERAGE_STAGE` controls rollout.

| Stage | Result |
| --- | --- |
| `baseline` (default) | Retain measurements so reviewers can establish the core baseline. |
| `advisory` | Show the 90% verdict in review reports once baseline results have been reviewed. |
| `enforce` | Require at least 90% on applicable changed executable lines. Unavailable changed-line evidence fails the gate. |

### Hosted baseline

The baseline comes from the `LLVM core coverage` job of a `Linux` run for a push
to `main`. Its job summary and `summary.md` in the
`llvm-core-coverage-<sha>-<attempt>` artifact give the product line, function and
branch totals. The artifact also keeps `coverage.info` and `coverage.txt`.

Artifacts expire, so publish the baseline by adding one row below in a pull
request. The reviewer opens the linked run and checks that it succeeded on
`main`, measured the named commit and configuration, and reports these totals.
Do not record a local measurement. Set the variable to `advisory` only after
the first row is merged. Add a row when the compiler, configuration or product
scope changes.

| Commit | Hosted run | Configuration | Lines | Functions | Branches |
| --- | --- | --- | --- | --- | --- |
| `14880ccbfcd6c0145f6ccc1b3441ac9bdb3ffe37` | [LLVM core coverage](https://github.com/isoduo/Isoduo/actions/runs/53096066535/job/164418227088) | Linux clang 18.1.3, Release, primary_core | 17997/18471 (97.4%) | 2890/3031 (95.3%) | 8275/10348 (79.9%) |

Switch stages after reviewing representative changes in the measured
configuration. Review changes to desktop-specific sources with their platform
checks and extend the measured configuration before enforcing on those files.

## Package case results

The package steps report through `RunCTestReport.cmake`, so each CTest case
appears in the job summary and in a `package-reports-*` artifact. The installed
testing consumers run inside `package_contract`. Their scenarios are listed as
`headless-consumer: <case>` and `assertion-consumer: <case>`. Package steps do
not retry a failed test.
