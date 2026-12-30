# Native clipboard candidate trial

This is the trial for #178. The `clipboard-stress` job of the Release
workflow runs it on every eligible manual dispatch on `main`, as an advisory
trial until [promotion](../../docs/release-stress-gate.md). Ordinary
`host_native`, `clipboard_contract` and the private clipboard run remain in
place. The desktop-free `clipboard_candidate_fixtures` and
`verification_preview` CTests cover evidence and selection.

## Reliability criterion set before trial

Require three consecutive distinct eligible manual Release dispatches on
the intended hosted image, each with **200 complete first-attempt passes**,
no retries, missing cases or unresolved failures. An unavailable desktop,
failed setup, timeout or cancellation breaks the sequence. Keep the first
attempt, investigate every interruption or failure, and record the cause
and correction before restarting the sequence. A rerun is diagnostic only.
Report attempted and completed iterations per appearance, first-attempt
successes per dispatch, elapsed suite seconds and total runner minutes
including setup and build. Report queue time separately.

## Non-publishing trial

Use a dedicated disposable GitHub-hosted Windows job with an interactive
desktop and the x64 Visual Studio environment. No concurrent UIA, input or
clipboard clients may share it. The verifier replaces clipboard contents
with fixture text. Never use a personal desktop. The job must depend on
successful Release eligibility for the manual dispatch on `main` and check
out `github.sha`. Pass `needs.decide.result` as `RELEASE_DECISION` and
`runner.environment` as `RUNNER_ENVIRONMENT`. Invoke only
`cmake -P cmake/ci/RunClipboardCandidate.cmake` in this trial step.

The command builds a fresh `windows-clang-cl-release` host at the clean
dispatch SHA and installs the pinned application-local Mesa. It holds the
desktop lock shared with the UIA suite and runs `--clipboard-only --repeat 100` once. Each Web and
Material pair has two AC08 rows per appearance, one for pointer selection,
copy, paste and undo, one for forced copy and paste contention. Both must
copy `Alpha`, paste `X Y` and restore the seeded text. The exit status and
all 400 ordered rows must agree. The key in the appearance column includes
the mode, SHA, run and attempt, preset, appearance and iteration.

The job uploads `clipboard.tsv`, `run.txt` and both logs from
`RUNNER_TEMP/clipboard-<run>-<attempt>` even on failure. Retain them. A partial file or
absent exit record leaves the trial incomplete. Separate `UNAVAILABLE`
setup, focus or hold failures from content failures. Keep local records
private. A release candidate's plan and inventory validation list
`clipboard_stress` for `windows-clang-cl-release`, and the job reports the
actual step outcome through `report-checks`. Cancellations and skips are
preserved.

Only the exact 100-per-appearance private AC08 repetition could retire,
after matching hosted evidence, joint promotion with #179 under #180 and
owner review. Keep real clipboard interoperability, author-machine checks
and manual publication.
