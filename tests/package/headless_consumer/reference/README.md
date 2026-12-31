# Save button reference scene

The installed Testing consumer draws a focused Web button saying “Save” in a
240 × 120 pixel light scene at 100% scale. It uses the bundled static Roboto
Mono Regular font. The single-file font lookup stays independent of native
font discovery. The CPU/GPU conformance tests and native typography tests
continue to cover their respective render and font paths.

Roboto Mono Regular comes from the Roboto Mono repository at commit
`7bf0b33178844cc7d0c9915b746ece1be7f46bea`, path
`fonts/ttf/RobotoMono-Regular.ttf`. The accompanying OFL.txt is from that
commit. The font SHA-256 is
`af0bff7599c3df3831755c16e39b3c496df74b8c8d8a1161b14dc8461be17cb4`.

Run the installed consumer's `headless_golden_same` CTest case to compare
against `save.png` (SHA-256
`e2b129238492006df351d738eb9390eeda0343036b7b1a9f181013c69f462b3c`).
To create a candidate, explicitly run the built
`headless_golden candidate <font> <reference> <new-output-directory>`.
Review the expected, actual and difference PNGs alongside the candidate before
replacing `save.png`. The comparison writes to a fresh output subdirectory on
mismatch. Magenta marks each differing pixel, including text and focus, with
black indicating unchanged pixels. The `headless_golden_candidate` CTest case
checks this update operation in the build directory and requires the committed
reference files to stay unchanged.

## Component showcase and settings form

| Reference PNG stem | Appearance | Scale | Text | Visible coverage |
| --- | --- | --- | --- | --- |
| showcase-web-light | Web light | 100% | English | Normal Reset, hovered Save, disabled Apply |
| showcase-material-dark | Material dark | 125% | Traditional Chinese | Normal Reset, held Save, disabled Apply |
| showcase-material-light-start | Material light | 150% | English | Focused slider at the start of a keyboard step, 0 ms |
| showcase-material-light-midpoint | Material light | 150% | English | Focused slider easing toward the new value, 75 ms |
| showcase-material-light-end | Material light | 150% | English | Focused slider settled at the new value, 150 ms |
| settings-web-dark | Web dark | 125% | Mixed | Focus, selected name text and validation error |
| settings-web-high-contrast | Web high contrast | 200% | Traditional Chinese | Focus and validation in a narrow viewport, with clipped and overflowing content |
| settings-material-high-contrast-wide | Material high contrast | 150% | Mixed | Selection and validation before resizing |
| settings-material-high-contrast-narrow | Material high contrast | 150% | Mixed | Same form after resizing, with horizontal text overflow and vertical clipping |

The high-contrast rows apply a test palette through the public palette
override API. This exercises each built-in appearance with high-contrast
colors while the native high-contrast variant remains reserved.

Traditional Chinese and mixed rows use the unchanged Adobe Source Han Sans TW
Regular 2.005 from commit `6c709ca72d3d7c46ab42ebecc1a26e7d69595a37`,
[SubsetOTF/TW/SourceHanSansTW-Regular.otf](https://github.com/adobe-fonts/source-han-sans/blob/6c709ca72d3d7c46ab42ebecc1a26e7d69595a37/SubsetOTF/TW/SourceHanSansTW-Regular.otf).
[SourceHanSansTW-OFL.txt](https://github.com/adobe-fonts/source-han-sans/blob/6c709ca72d3d7c46ab42ebecc1a26e7d69595a37/LICENSE.txt)
is the unmodified upstream license. The consumer checks both SHA-256 values
before building. The renderer checks glyph coverage with the explicit font
file. English rows use the pinned Roboto Mono.

Run `ctest -R '^headless_reviewed_'` in the installed consumer build. Each
reference case compares two fresh sessions exactly. The matrix check
requires every named PNG and distinct animation checkpoints. The two
midpoint controls remove the focus indicator and displace the title
independently. They must produce a same-size mismatch and the three
comparison images.

To propose an update, run
`headless_reviewed <png-stem> candidate <reference-directory> <new-output-directory>`.
The candidate is written to `rendered/candidate.png`. Run
`headless_reviewed <png-stem> same <reference-directory> <another-new-output-directory>`
against the current baseline to produce the expected, actual and difference
PNGs for any mismatch. Include the comparison evidence with the proposed
change and explicitly replace only the intended PNGs. New rows have no prior
reference. For those rows, provide the candidate and an independent rerender
for review. Rerun CTest with the proposed PNGs. Automated checks never
replace reference files.
