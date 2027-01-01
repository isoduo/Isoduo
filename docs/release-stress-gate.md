# Release stress gate

A manual **Release** dispatch on `main` runs `clipboard-stress` and
`uia-stress` after `decide` succeeds. Each job takes its own disposable
GitHub-hosted Windows runner and checks out the dispatch SHA. PRs, pushes,
tags, schedules and manual full verification cannot start either suite.

Whether the results decide the draft depends on one committed file,
`cmake/ci/StressPromotion.json`. **It does not exist yet.** The runs under
[Trial evidence](#trial-evidence) complete both streaks. No tag run has shown
the exclusion of both suites yet. Committing the record is the author's
decision.

| Record | Stress jobs | Draft |
| --- | --- | --- |
| Absent | Advisory trials. `continue-on-error` applies. | `draft` needs only `decide` and `archives` and does not wait for the trials. |
| Complete | Required. | `draft-promoted` waits for both suites and both archive jobs, then applies the gate. |
| Present but partial or malformed | `decide` fails, so none start. | No draft. The `release_promotion` CTest fails too. |

A damaged record stops the release instead of returning the suites to
trials.

## Trials while unpromoted

Each job reports its step outcome through `report-checks`. The advisory
**Candidate verification report** lists `clipboard_stress` and `uia-stress`
as `trial` rows with their outcome, or `missing` when a job reported nothing.
A failed or cancelled trial does not change the draft. GitHub may show the
workflow run as successful when a trial job failed, so read the report or the
job list.

Because the Release concurrency group does not cancel runs, a second dispatch
waits for the trials of the first even after its draft exists. Cancelling the
first run also cancels its trials, which breaks a reliability streak.

The clipboard job uploads its TSV, run record and logs as
`release-evidence-<attempt>-clipboard`, subject to the repository's artifact
access and retention.

The UIA evidence directory never leaves its runner. The job uploads one derived
file, `outcomes.tsv`, as `release-evidence-<attempt>-uia`, on success and on
failure. See [the UIA trial](uia-candidate-trial.md#outcome-table). It is a
record for people. The gate reads only the receipt.

## Trial evidence

Five consecutive dispatches ran for
`14880ccbfcd6c0145f6ccc1b3441ac9bdb3ffe37` on 2027-01-01. Every suite passed on
the first attempt of its run, without a retry or a missing case. The UIA
preflight passed for both appearances in every run. The last three columns are
runner minutes.

| Run | Clipboard | UIA | `clipboard-stress` | `uia-stress` | Whole run |
| --- | --- | --- | --- | --- | --- |
| [53099732952](https://github.com/isoduo/Isoduo/actions/runs/53099732952) | 200 of 200 | 40 of 40 | 8.9 | 13.2 | 76.7 |
| [53103938256](https://github.com/isoduo/Isoduo/actions/runs/53103938256) | 200 of 200 | 40 of 40 | 7.6 | 11.5 | 61.1 |
| [53107082048](https://github.com/isoduo/Isoduo/actions/runs/53107082048) | 200 of 200 | 40 of 40 | 7.1 | 10.3 | 84.7 |
| [53111164303](https://github.com/isoduo/Isoduo/actions/runs/53111164303) | 200 of 200 | 40 of 40 | 8.8 | 12.4 | 86.6 |
| [53115362075](https://github.com/isoduo/Isoduo/actions/runs/53115362075) | 200 of 200 | 40 of 40 | 7.4 | 12.2 | 62.8 |

The suites themselves take less time than their jobs, which also set up and
build:

| Run | Clipboard suite, seconds | UIA suite, seconds |
| --- | --- | --- |
| 53099732952 | 235 | 512 |
| 53103938256 | 208 | 458 |
| 53107082048 | 210 | 362 |
| 53111164303 | 233 | 441 |
| 53115362075 | 215 | 439 |
| Average | 220 | 442 |

The clipboard job prints its suite time in its log. The UIA time runs from the
end of the printed plan to the suite's verdict and includes the preflight.

The automatic draft of each run was deleted before the next dispatch, because
an existing draft makes a dispatch ineligible.

## Promotion

Commit the record only after both criteria are met, from
[the clipboard trial](../cmake/ci/ClipboardCandidate.md) (three dispatches)
and [the UIA trial](uia-candidate-trial.md) (five dispatches). The record is
the author's statement about those runs. CI checks its shape, not whether the
runs happened or were consecutive.

```json
{
  "version": 1,
  "clipboard_stress": [
    {"revision": "<40 hex>", "run_id": 1, "attempt": 1, "web": 100, "material": 100}
  ],
  "uia-stress": [
    {"revision": "<40 hex>", "run_id": 1, "attempt": 1, "web": 20, "material": 20}
  ]
}
```

`clipboard_stress` needs exactly three entries and `uia-stress` exactly five,
with distinct `run_id` values within each list and `attempt` 1. No other
member is accepted. The example above is too short to be valid.

## The gate

`draft-promoted` runs `cmake/ci/GateRelease.cmake` before the eligibility
recheck. It blocks the draft unless all of these hold.

- The run is a manual dispatch on `main`, and `decide` read the same record.
- `decide`, `archives` (both archive jobs), `clipboard-stress` and
  `uia-stress` each concluded `success`.
- Each suite supplied one receipt naming this repository, SHA, run, attempt
  and `windows-clang-cl-release`, with 100 or 20 iterations per appearance.

A stress job writes its receipt only after its own inventory accepted every
first-attempt iteration. Receipts from another attempt are not accepted, so
"Re-run failed jobs" cannot combine an earlier pass with a later one. "Re-run
all jobs" or a new dispatch starts over.

The draft job then repeats `DecideRelease.cmake` and creates the draft on the
dispatch SHA, even if `main` has advanced. GitHub offers no atomic "create
unless a draft exists", so a draft made by hand between those two steps is
not detected. Check the Releases page for a second draft before publishing.

## Before publishing

Promotion does not remove these.

- Author-machine verification ([ADR 0021](adr/0021-cpp-cmake-and-private-verification.md)).
- Real IME interaction, mixed-DPI transitions and clipboard interoperability
  with real services.
- Reviewing the draft and publishing it by hand.

After promotion and owner review, two private repetitions can be retired for
a matching SHA and configuration: the 200-iteration clipboard run (100 per
appearance) and the 40-invocation full UIA run (20 per appearance). Keep both
until then.

## Runner cost

Each dispatch adds two Windows jobs with their own desktop build, limited to
60 minutes for clipboard and 120 minutes for UIA. Measured over the five trial
dispatches, `clipboard-stress` took 8.0 runner minutes on average (7.1 to 8.9)
and `uia-stress` 11.9 (10.3 to 13.2). Both include setup and build. A complete
dispatch with its archive jobs took 74.4 (61.1 to 86.6). Neither stress job
waited more than 4 seconds for a runner.
