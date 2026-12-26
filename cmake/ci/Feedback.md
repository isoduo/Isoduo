# CI feedback baseline

Measure one triggering event at a time. Core, Render and Linux are required
in the baseline layout. Include UIA trial to account for its runner time
independently of the required result. The reporter consumes existing Actions
data and can run after the workflows finish or while results are incomplete.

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

~~~sh
cmake "-DRUNS_FILE=$scratch/runs.json" "-DJOBS_DIR=$scratch" \
  "-DREVISION=$revision" "-DEVENT=$event" "-DTRIGGERED_AT=$event_time" \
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
