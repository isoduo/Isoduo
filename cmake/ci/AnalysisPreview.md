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

To exercise the comparison locally, configure a preset with clang-tidy,
clang-query and clang-scan-deps available. Run
`ctest --test-dir <build> -V -R "^analysis_preview_fixtures$"` for a
self-contained Git and Clang example. For a checkout with the event
variables above, run the usual analysis CTests on a prepared build with
generated headers present. Source archives retain their full release
checks. Local runs without a tested SHA perform ordinary analysis only.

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
