# PR03 and PR04 on Windows

Render runs `host_pr03_oracle` and `host_pr04_manifest` in the ordinary
Windows native group. The existing `host_native` plan entry covers that
command on windows-clang-cl-release. Keep full execution during #146.
The preview fixture covers Windows font changes, component changes, full
verification and fallback. The shared verdict fixtures reject missing,
duplicate, failed, skipped, cancelled and stale required results.

## Review a gallery

Extract the PR04 artifact for the expected SHA and attempt. Open `index.html`
and click each image to see the full 960 × 720 V01 CPU reference at 100%.
Check the SHA, configuration and SHA256SUMS digest against the capture log.
Record an explicit accept or request changes decision for typography,
spacing and visual presentation across all 16 variants. Identify any
affected variants. Retain the demo font-switch trial and actual display
checks for legibility, scale changes and input candidate placement.
Keep MX01, GC01, VC01 and vertical text checks in place.

To reproduce from a clean windows-clang-cl-release build, supply a new
output directory and the full tested commit.

```
cmake -DBUILD=build/Release -DOUTPUT=<new-directory> -DREVISION=<sha> -P tests/pr04/capture.cmake
```

Add `-DVERIFY_ONLY=ON` before `-P` to recheck the files against the same
binary and saved digests without capturing again. Keep generated evidence
outside Git. Timing for MingLiU is report-only, including absence or
rejection. A missing timing row leaves the report incomplete.

## Trial protocol

Run the two trials serially after the regular desktop checks. PR03 runs
last, only in a disposable GitHub-hosted Windows VM. It rejects preinstalled
Ubuntu, uses the Ubuntu Regular fixture from the pinned HarfBuzz archive
and checks DirectWrite independently before querying Isoduo in a fresh
process. Exit 77 means unavailable. A catalog miss or silent fallback
after registration is a product failure. Neither earns coverage.

For each trial require ten consecutive successful first attempts on
distinct hosted runs with unchanged setup before considering promotion.
Retain SHA, configuration, run and attempt, step outcomes, durations and
gallery digest. Investigate failures and gaps before restarting the count.
A retry only diagnoses the first result. Demonstrate a controlled failure
in a separate hosted run and confirm it remains visible. Keep trial results
separate from required checks, selective activation and the UIA trial.
No acceptance step retires during preparation.

Both trials reuse one Release build and add no jobs. Budget up to 180 s
of capture and 60 s of font execution plus validation and upload. The
uncompressed images total about 42 MiB. Measure incremental runner time
from the hosted steps, including upload, before claiming savings.
