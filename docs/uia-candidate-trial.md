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
timeout or cancellation. The job uploads none of it. On failure it prints the
failed iteration's case outcomes to the job log.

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
