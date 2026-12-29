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
black indicating unchanged pixels.
