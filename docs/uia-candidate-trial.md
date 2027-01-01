# Windows UIA candidate trial

The plan entry for #179 is
`uia-stress:windows:windows-clang-cl-release`, with status `trial` until
[promotion](release-stress-gate.md) and `required` after it. The `uia-stress`
job of the Release workflow runs `cmake/ci/RunUiaCandidate.cmake` on every
eligible manual dispatch on main, after Core, Render and Linux release
eligibility succeeds for the dispatch SHA. It uses that SHA even if main
advances.

On a disposable Windows VM with an unlocked interactive session, give
the trial exclusive use of the desktop, focus and clipboard. Use a fresh
profile and no other interactive jobs, remote input or clipboard sharing.
Install the same verified application-local Mesa used in the ordinary
UIA trial. Build the clean pinned SHA with the Windows clang-cl Release
desktop preset and at most two build jobs.

The adapter builds only the UIA client and host, writes the candidate plan
and calls `cmake -P cmake/ci/RunUiaStress.cmake` with the following `-D`
values before `-P`.

- `ELIGIBLE_REVISION` is the full SHA returned by the caller's successful
  eligibility step.
- `PLAN` is the candidate preview JSON for that dispatch and attempt.
- `BUILD_DIR` is the absolute configured and built Release directory.
- `EVIDENCE_DIR` is a fresh absolute path outside the checkout.
- `ISOLATED_DESKTOP=ON` attests exclusive allocation by the caller.

The runner checks the Actions identity, plan and build stamp, takes the
profile-local desktop lock shared with the clipboard suite, and preflights both appearances. A preflight
failure is an infrastructure or startup diagnostic requiring investigation.
After preflight, each first attempt starts a fresh full UIA client and its
host processes. Evidence includes the configured appearance, iteration,
SHA and dispatch attempt, the complete log and CTest XML. The full client
asserts the normal host exit and both UIA18 host exit codes. The inventory
checks the individual case outcomes and the logical size assertion.
Keep the entire evidence directory private and discard the VM on success,
timeout or cancellation. None of its files is uploaded.

## Outcome table

The job uploads `outcomes.tsv` as `release-evidence-<attempt>-uia` whether the
suite passes or fails. Keep it as the record of each first attempt. It names
the repository, SHA, run, attempt and configuration, followed by one row per
appearance, iteration and case.

| Row | Outcomes | Meaning |
| --- | --- | --- |
| `preflight` (iteration 0) | `not-started`, `interrupted`, `passed`, `failed` | Whether the desktop and host were usable. Anything but `passed` is a setup or infrastructure problem. |
| `iteration` | `not-started`, `interrupted`, `passed`, `failed` | `interrupted` was running when the job stopped. `not-started` never ran. |
| Case, host exit or CTest result | `passed`, `failed`, `missing`, `duplicate`, `unrecognized` | Judged by the same rules as the inventory. Listed for finished iterations. |

The table is rewritten as the run proceeds, and the suite's step times out
before its job, so finished iterations survive a timeout. If the build fails,
every row is `not-started`. Names and outcomes come from fixed lists. Log
lines, window text, paths, user and machine names and display details are not
copied. A case which needs its log for diagnosis must be reproduced, since the
log is discarded with the runner.

Before considering promotion, require five consecutive eligible isolated
dispatches with 40 of 40 first attempts passing in each. Count only the
first attempt for each dispatch. Investigate any failure or unavailable
environment, retain the original evidence and restart the streak after
corrective changes. Record runner minutes including setup and teardown,
preflight result, test duration, failure classification and the tested
SHA/configuration. Hosted exclusions and an incomplete and controlled
failure run must also be demonstrated without drafting a release.

Passing this trial covers the private full UIA repetition of 20 runs per
appearance for the matching configuration. Physical DPI transitions,
actual IME interaction and the independent optional UIA trial have their
own evidence. Removing the local repetition requires matching evidence
and owner review. The release decision requires promotion of both #178
and #179 and the archive checks under #180. See the
[release stress gate](release-stress-gate.md).
