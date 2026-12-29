# Fixed source archives, no package manager

- HarfBuzz 14.6.0, commit `c7a7457b7385f33178e8cf87615ca077a810bbe7`:
  https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/c7a7457b7385f33178e8cf87615ca077a810bbe7
  SHA256 `10dcea60bd85ff219490d55525630650ac8c57044c4efdc878162f286451775b`
- FreeType 2.14.1, commit `526ec5c47b9ebccc4754c85ac0c0cdf7c85a5e9b`:
  https://codeload.github.com/freetype/freetype/tar.gz/526ec5c47b9ebccc4754c85ac0c0cdf7c85a5e9b
  SHA256 `d24f53b60034dc5c48e90d122d432a8f04a05b9e0a98c8d8e49b4a759207ce2e`

Archives retain upstream copyright and license documents; CMake verifies archives before extraction.
Extraction skips only the non-build CLAUDE.md symlink. Sources are expanded under ignored build/sources.
FreeType optional Zlib/BZip2/PNG/Brotli/HarfBuzz auto-hinting dependencies disabled. HarfBuzz links FreeType; experimental raster/vector/GPU, subset, CLI tools disabled.
Khronos headers come from the preceding minimal-build prototype. Native font
discovery uses locally installed fonts. The [reference scene](../tests/package/headless_consumer/reference/README.md)
pins a separate font fixture for CPU comparison tests.

- LodePNG, commit `fd467c099360e7f35e9be8a5d5041d91f7d2f905`:
  https://codeload.github.com/lvandeve/lodepng/tar.gz/fd467c099360e7f35e9be8a5d5041d91f7d2f905
  SHA256 `f4bd50b5d4e33cbe5dc4af1f8fa8c238f5bbdab2f1d591e10817879ccdf70a67`.
  Only the opt-in Testing archive compiles LodePNG. That package installs its license.

# Pinned Khronos headers

Vendored source only; no package manager and no configure-time network access.
The full upstream licenses are retained in each header.

- glcorearb.h: OpenGL-Registry commit `6af574a14089ccfee87efe230ebcdd8742859813`, `api/GL/glcorearb.h`.
  Source: https://github.com/KhronosGroup/OpenGL-Registry/blob/6af574a14089ccfee87efe230ebcdd8742859813/api/GL/glcorearb.h
  SHA256: `65fae555a8b3b5709099837001e0c14228b3e45651e2d0fa2ad22649833921e1`
- KHR/khrplatform.h: EGL-Registry commit `db3425b8246136faccb5e2782b5694960bd6edf1`, `api/KHR/khrplatform.h`.
  Source: https://github.com/KhronosGroup/EGL-Registry/blob/db3425b8246136faccb5e2782b5694960bd6edf1/api/KHR/khrplatform.h
  SHA256: `7b1e01aaa7ad8f6fc34b5c7bdf79ebf5189bb09e2c4d2e79fc5d350623d11e83`

The small local GL symbol table is probe code, not a production loader dependency decision.

MVP reuse: source archives and GL headers copied unchanged from prototype branch codex/prototype-selfdraw-editing, commit 7950cab4d81f8c4b57d3368fa8e77a0faee16020. The MVP extracts and adapts the GL bootstrap, shaping and rasterization approach; it does not include prototype entry points, UIA providers or benchmark fixtures.

The generated [third-party notices](../THIRD_PARTY_NOTICES.txt) contain the shipped licenses. The original source archives remain unchanged.

# Unicode data

- VerticalOrientation-18.0.0.txt (Unicode Character Database, UAX #50 Vertical_Orientation), copied unchanged:
  https://www.unicode.org/Public/18.0.0/ucd/VerticalOrientation.txt
  SHA256 `0803e09669d7aa7137de678e55b848bd418c6632694fa1b05f0b40941103c748`
- LICENSE-UNICODE-V3.txt (Unicode License v3), copied unchanged: https://www.unicode.org/license.txt
  SHA256 `e7a93b009565cfce55919a381437ac4db883e9da2126fa28b91d12732bc53d96`

`src/vertical_orientation_data.inc` is generated from the data file with `third_party/unicode/gen_vertical_orientation.cmake`
(only the non-default values are written; every other code point is R). To move to a newer Unicode version, replace the
two files, update `cmake/ThirdPartyManifest.cmake`, run the generator with the new input path, and regenerate the notices.

```sh
cmake -DSOURCE=third_party/unicode/VerticalOrientation-18.0.0.txt -DTARGET=src/vertical_orientation_data.inc -P third_party/unicode/gen_vertical_orientation.cmake
```

## Vulkan headers

The private Vulkan-Headers subset is pinned to `vulkan-sdk-1.4.363.0`, commit
`6802bb4733b63ed5efd3adb308a6c885ef180ea1`. The file inventory and checksums are in
`cmake/ThirdPartyManifest.cmake`.
Source: https://github.com/KhronosGroup/Vulkan-Headers/tree/6802bb4733b63ed5efd3adb308a6c885ef180ea1

# Test-only sources

- GoogleTest and GoogleMock v1.17.0, commit `52eb8108c5bdec04579160ae17225d66034bd723`
  from https://codeload.github.com/google/googletest/tar.gz/52eb8108c5bdec04579160ae17225d66034bd723
  SHA256 `745c55415660044610f7fcd3af7a6420d5de16a7dbb9ebfe2e131275676232be`.
  [googletest.tar.gz](googletest.tar.gz) retains the upstream BSD 3-Clause
  [LICENSE](https://github.com/google/googletest/blob/52eb8108c5bdec04579160ae17225d66034bd723/LICENSE).
  Only test builds use this archive. No test framework ships in the installed package.

- Google Benchmark 1.9.4 at commit `eddb0241389718a23a42db6af5f0164b6e0139af`
  from https://codeload.github.com/google/benchmark/tar.gz/eddb0241389718a23a42db6af5f0164b6e0139af
  has SHA256 `5580831930bafe41ecb74f2af47d9adcec25d5bb02c30228d37b7032e0aa6122`.
  [benchmark.tar.gz](benchmark.tar.gz) retains the upstream Apache 2.0
  [LICENSE](https://github.com/google/benchmark/blob/eddb0241389718a23a42db6af5f0164b6e0139af/LICENSE).
  The archive is used only by the optional benchmark executables.

# CI-only tools

- mesa-dist-win 26.2.5 MSVC, used only for Windows llvmpipe CI, not distributed with Isoduo:
  https://github.com/pal1000/mesa-dist-win/releases/download/26.2.5/mesa3d-26.2.5-release-msvc.7z
  SHA256 `997123ef4ce8896204ab912d5b54f19372c487ff9835bcefafa2fca23b8953c2`
  Version 26.2.6's MSVC package omits OpenGL because of its documented build regression.

- glslang 16.6.0 release binaries for shader regeneration:
  - https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-windows-x86_64-release.zip
    SHA256 `82bf434e69b9bb4829de7e2b4bc2c5e7a7861e53d66cf75e5cc70f5f694a8d9b`
  - https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-linux-x86_64-release.tar.gz
    SHA256 `2c34071f56ecf39d16233294d3739cf43f981fd39080f2fd9dccb782101191ce`

- Windows Vulkan tests use mesa-dist-win's lavapipe ICD with the runner image's
  System32 Vulkan loader. The SDK installer runs in copy-only mode. CI registers
  the ICD and explicit validation layer manifests on the disposable Windows runner.
- LunarG Windows x64 SDK 1.4.363.0 supplies spirv-val and the Khronos validation layer:
  https://sdk.lunarg.com/sdk/download/1.4.363.0/windows/vulkansdk-windows-X64-1.4.363.0.exe
  SHA256 `94a82d378f7a5e3e54c9db7d2fb7016af136e14ac0a18dbf0f2f67a36352d141`
