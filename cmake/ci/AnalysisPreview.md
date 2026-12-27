# Static analysis preview

Core, Linux, Render and UIA trial check out full history and set
`PREVIEW_BASE` and `PREVIEW_HEAD` to the PR commit IDs and `PREVIEW_FULL`
to the string `true` or `false` from the full-verification override.
Keep these values aligned with the Core plan, including any new override.
Actions supplies `GITHUB_SHA` (the tested checkout), `GITHUB_EVENT_NAME`
and `GITHUB_STEP_SUMMARY`. Each analysis category invokes the same
`PreviewVerification.cmake` decision on that checkout. This needs no
cross-job artifact or scheduling dependency.

The ordinary CTests always run their complete inventories first. Only
an incremental-eligible code plan can narrow the second scan. The plan's
`analysis_changes` array contains status and path pairs such as
`M:src/components/button.cpp` from the complete PR diff. For modified
headers, `clang-scan-deps` from Clang tools reads this build's original
compile commands in batches. Every command for a selected source stays
together. A missing scanner, unsupported dependency graph, unmapped or
removed input, unknown override or failed comparison of Git revisions
keeps full scope. Added headers also use full scope because they can
change how existing includes resolve. Repository-wide checks, including
catch-site counts, stay outside the proposed shard selection.

To exercise the comparison locally, configure a preset with Git 2.23 or
newer, clang-tidy, clang-query and clang-scan-deps available. Run
`ctest --test-dir <build> -V -R "^analysis_preview_fixtures$"` for a
self-contained Git and Clang example. For a checkout with the event
variables above, run the usual analysis CTests on a prepared build with
generated headers present. Source archives retain their full release
checks. Local runs without a tested SHA perform ordinary analysis only.

The preview fixtures create their own Git histories. Without Git, local
CTest omits both preview fixtures and the checkout-specific assertion in
`verification_verdict`. Without clang-scan-deps, only the analysis preview
fixture is omitted. The full clang-tidy and clang-query checks still run
when installed. Set `-DISODUO_CLANG_SCAN_DEPS:FILEPATH=` at configure time
to reproduce that case, or `-DCMAKE_DISABLE_FIND_PACKAGE_Git=ON` to disable
Git discovery for fixture registration. Reconfigure after installing tools.
With `CI=true`, test configuration requires all four tools. Run
`ctest --test-dir <build> --output-on-failure -R "^preview_prerequisites$"`
to check registration and CI diagnostics. The analysis preview fixture
also checks that a missing scanner keeps all inputs for a changed header.

## Evidence for the selection trial

Collect the existing analysis artifacts under
`<build>/analysis/<category>/`. Categories are `identifier_naming`,
`empty_catch` and `exception_escape` where applicable.

- Numbered `.txt`, `.result` and `.log` files record each full shard's
  input list, outcome and tool diagnostics. CTest retains the scheduler
  log in `Testing/Temporary/LastTest.log`.
- `preview/` holds the local planner output when available and the proposed
  manifests. A smaller selection runs the same checks with the same
  one-to-four shard limit after the full shards finish. Identical inputs
  reuse the current full result. The preview cannot excuse a failed shard.
- `preview/comparison.json` identifies `revision`, `configuration` (preset),
  `category`, `scope` and `reason`. Join it to the matching workflow attempt
  and ordinary plan using the tested SHA and preset. Keep the enclosing
  job's required or trial status. `full_status` and `preview_status` describe
  the two scans. `full_diagnostics`, `preview_diagnostics` and
  `missed_diagnostics` contain distinct primary findings, with repeated
  header reports collapsed within that configuration and category.
  Review full-only findings alongside the shard logs. Count no comparison
  with missing evidence, mismatched identities or `comparison: incomplete`.
- `analysis/fixtures/changed-header.json` and the step summary show a
  deliberate changed-header violation and an unrelated full-only finding.
  This synthetic revision is excluded from trial evidence.

## Advisory PR comparison

Core runs **Selection comparison** after **Verification verdict** on PRs.
It has no dependents and cannot change the verdict. Full verification
continues on every PR. The artifact `selection-comparison-<attempt>`
contains the request, plan, verdict, command reports, raw analysis
artifacts, `summary.md` and `comparison.json`. Keep it with the public
run and job URLs before artifact expiry. Render's naming, Release and
Debug artifacts now end in `-analysis-<attempt>`.

Each analysis job supplies `PREVIEW_PR` along with the existing preview
inputs. Its local plan includes the caller's repository, PR number and
run ID with attempt. The scan records the SHA256 of that plan with Linux
line endings to match Core's plan bytes. The comparison checks this digest,
the tested revision, category and configuration, shard manifests, results
and logs. A full scan can stand in for the preview only with identical
inputs. An omitted analysis command loses **all** its inputs and findings.
For retained commands compare full-only findings within that scan.
Preview-only diagnostics also require review, even when both scans pass.
If only one scan fails and it has no unique diagnostic to explain the
failure, the comparison is incomplete. Neither case changes the verdict.

The `omissions` object records reasons and actual command results. Each
`analyses` entry contains `omitted_inputs` and the diagnostic arrays.

The summary measures full execution through the required verdict using
the attempt's Actions timestamps and per-preset compiler cache counters.
Use run creation as the event proxy on the first attempt and attempt
startup for retries. Actions indexes these jobs by PR head. The checks
themselves use the tested merge SHA. The advisory job and independent
UIA trial are outside that measurement. Missing API data leaves timing
unavailable. Shared builds and parallel jobs prevent inferring selective
elapsed time or savings from omitted command counts.

### Reviewing and counting comparisons

Keep one directory per downloaded attempt outside the repository.
Extract the artifact directly into that directory. Add `run.json` from
`GET /repos/{owner}/{repo}/actions/runs/{run_id}/attempts/{attempt_number}`
**after completion**. The in-progress timing snapshot cannot establish
completion. Retain unsuccessful runs for review too.

For each unresolved finding inspect the failing cases, raw logs and
reruns. A failed group can include passing checks. Link the evidence in
a private `review.json` alongside `request.json`, keyed by the finding's
`id` from `comparison.json`. The ID binds the review to the plan digest,
configured check or scan and specific finding. For example

```json
{
  "<finding id>": {
    "classification": "flaky",
    "evidence": "<case, run links and explanation>"
  }
}
```

Use `confirmed-miss`, `flaky`, `infrastructure` or `covered`. Use `covered`
for an independently covered failure or a duplicate of a documented
finding, citing the related case. Account for grouped command failures
and individual lost diagnostics without confirming the same miss twice.
A retry success alone cannot classify a failure.

From the repository root run

```sh
cmake -DINPUT=<attempts-directory> -DOUTPUT=<private-report.json> -DREPOSITORY=isoduo/Isoduo -P cmake/ci/CountComparisons.cmake
```

The counter reruns comparison from the raw inputs. Only complete Core PR
attempts with matching final run records contribute to `distinct_prs`.
Multiple attempts or revisions add one PR number. Missing, mismatched,
cancelled and unresolved attempts remain visible in `attempts`. Inspect
every attempt, including unresolved findings on a PR with a later clean
run. The count grants no rollout approval. For #160 retain the change
mix, gaps, costs, confirmed misses, regression fixtures and corrected
policy rechecks. Full verification stays active pending owner review.
