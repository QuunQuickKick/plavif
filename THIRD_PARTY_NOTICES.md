# Third-party notices

`plavif.exe` built by this project is statically linked against the open-source
components listed below. Their license texts are bundled with the binary
distribution (`plavif-<version>-windows-x64.zip`, in `licenses/`) and are also
present in the corresponding source directories / submodules.

The plavif-specific code in this repository is licensed under the BSD-3-Clause
license, Copyright (c) 2026 QQK; see `LICENSE`. Generic helpers (text/path/file
handling, console logging, progress window and WIC/metadata helpers) come from
the separate **pltools common core** project
(https://github.com/QuunQuickKick/plcommon), also BSD-3-Clause, Copyright (c)
2026 QQK, vendored at a fixed commit under `common/pltools-common/` (see
`common/pltools-common.pin.json`). Its license text is bundled as
`licenses/LICENSE.pltools-common`. The components below remain under their
own licenses; all of them are permissive and compatible with BSD-3-Clause.

## Components linked into the binaries

| Component | Revision | License | Copyright / project |
|---|---|---|---|
| **libavif** | `32150627` (v1.4.2 + post-release fixes, 2026-12-30; upstream version string 1.4.2) | BSD-2-Clause; bundled libyuv subset under BSD-3-Clause; `src/obu.c` under BSD-2-Clause (VideoLAN / dav1d authors) | Copyright 2019 Joe Drago and contributors — https://github.com/AOMediaCodec/libavif |
| **SVT-AV1** (`SvtAv1Enc`) | `2b58f5bf` (v4.3.1 + post-release fixes, 2026-12-28; upstream version 4.3.1) | BSD-3-Clause Clear (no express patent grant) **and** Alliance for Open Media Patent License 1.0 | Copyright (c) 2021, Alliance for Open Media; Intel Corporation and contributors — https://gitlab.com/AOMediaCodec/SVT-AV1 |
| **fastfeat** (bundled in SVT-AV1, `third_party/fastfeat`) | as shipped with SVT-AV1 commit `2b58f5bf` | BSD-3-Clause style (non-endorsement: University of Cambridge) | Copyright (c) 2006, 2008 Edward Rosten |
| **x86.h** (bundled in SVT-AV1, `third_party/aom/aom_ports`) | as shipped with SVT-AV1 commit `2b58f5bf` | BSD-2-Clause **and** Alliance for Open Media Patent License 1.0 | Copyright (c) 2016, Alliance for Open Media |
| **libaom** (encoder only) | `1ac0eace` (v3.15.3 + post-release fixes, 2026-12-21; upstream version 3.15.3) | BSD-2-Clause **and** Alliance for Open Media Patent License 1.0 | Copyright (c) 2016, Alliance for Open Media — https://aomedia.googlesource.com/aom |
| **fastfeat** (bundled in libaom, `third_party/fastfeat`) | as shipped with libaom commit `1ac0eace` | BSD-3-Clause style (non-endorsement: University of Cambridge) | Copyright (c) 2006, 2008 Edward Rosten |
| **x86inc.asm** (bundled in libaom, `third_party/x86inc`) | as shipped with libaom commit `1ac0eace` | ISC (permission to use, copy, modify, and/or distribute) | Copyright (C) 2005-2019 x264 project |

Notes:

- **libavif** is built with `AVIF_LIBYUV=OFF`; libavif still compiles its
  bundled subset of libyuv (`third_party/libyuv/source/*.c`, BSD-3-Clause) for
  RGB↔YUV conversion. libavif's `LICENSE` file contains all applicable texts.
- **SVT-AV1** unconditionally links `third_party/fastfeat` into `SvtAv1Enc`.
  Its license is not part of SVT-AV1's top-level `LICENSE.md`, so the separate
  `third_party/fastfeat/LICENSE` is included as
  `licenses/LICENSE.SVT-AV1-fastfeat`.
- **libaom** also compiles its own copy of `third_party/fastfeat` into
  `aom.lib` (encoder). Its license is bundled separately as
  `licenses/LICENSE.aom-fastfeat`; it is the same Edward Rosten license text
  as SVT-AV1's copy (only whitespace differs).
- **SVT-AV1**'s `third_party/safestringlib` (MIT) is only compiled when the C
  runtime lacks `strnlen_s`/`strncpy_s`/`strcpy_s`; the MSVC build uses the
  UCRT functions, so it is not linked.
- **SVT-AV1** includes `third_party/aom/aom_ports/x86.h` from `common_dsp_rtcd.c`
  (BSD-2-Clause, Copyright (c) 2016 Alliance for Open Media, plus the AOM
  Patent License 1.0). The same license texts are bundled as
  `licenses/LICENSE.aom` and `licenses/PATENTS.aom`; the other files under
  `third_party/aom/inc` are headers not used by the encoder library.
- **libaom** is built with `CONFIG_AV1_DECODER=0` and encoder only. Its
  `third_party/x86inc/x86inc.asm` (ISC) is included by libaom's x86 assembly
  files, so its notice is bundled as `licenses/LICENSE.aom-x86inc.txt`.
  libaom's `third_party/highway` (BSD-3-Clause) is not linked in this build
  (`CONFIG_HIGHWAY=0`); `third_party/highway/LICENSE-BSD3` is still bundled as
  `licenses/LICENSE.aom-highway` for completeness.
- **AOM Patent License 1.0** is a patent license, separate from the copyright
  licenses above. It is included as `licenses/PATENTS.SVT-AV1` and
  `licenses/PATENTS.aom`. SVT-AV1's BSD-3-Clause Clear license itself grants no
  patent rights.
- `plavif.exe` additionally uses Windows Imaging Component (WIC) and other
  Windows system DLLs provided by the operating system; those are not
  redistributed with this project.
- The executables are built with MSVC and statically link the Microsoft C/C++
  runtime; redistribution of that runtime is covered by the Microsoft Visual
  Studio license terms and requires no separate open-source notice.

### Not linked into the binaries of this build

- **libavif apps / tests** (not built): zlib, libpng, libjpeg-turbo, libxml2,
  argparse, GoogleTest, and the IJG `iccjpeg` code used only by the upstream
  apps. They are not required by plavif.
- **SVT-AV1 apps / tests** (not built): svt-av1 app, GoogleTest,
  `third_party/safestringlib` (see above).
- **libaom tools / tests / examples** (not built): `third_party/libwebm`,
  `third_party/libyuv`, GoogleTest, and `aomdec` / `aomenc`.
- **Highway**: not linked by libaom in this configuration (see above).

## Build-only tools (not distributed)

- **NASM** (BSD-2-Clause) — downloaded to `deps/nasm` by `build.ps1` to
  assemble the x86 SIMD code of SVT-AV1 and libaom. Not part of `dist/`.
- **Perl** (Artistic License / GPL, as shipped with Git for Windows) — used by
  libaom's build scripts. Not part of `dist/`.
- **CMake / Ninja / Git / Visual Studio Build Tools** — build environment.

## Test-only dependencies (not part of the distributed binaries)

`tests/requirements.txt` installs packages into a local Python virtual
environment for generating synthetic test images and running the test-suite:

- Pillow — MIT-CMU License (with AVIF support by Pillow 13)
- numpy — BSD-3-Clause (with 0BSD, MIT, Zlib and CC0-1.0 components)
- tifffile — BSD-3-Clause
- imagecodecs — BSD-3-Clause (its wheels bundle additional codecs under their
  own permissive licenses)

## License files bundled with the binaries

`dist/licenses/` in `plavif-<version>-windows-x64.zip` contains:

- `LICENSE.plavif` — BSD-3-Clause license of plavif's own code
- `LICENSE.pltools-common` — BSD-3-Clause license of the pltools common core
- `LICENSE.libavif` — BSD-2-Clause / BSD-3-Clause / IJG texts for libavif and
  its bundled parts
- `LICENSE.SVT-AV1` — BSD-3-Clause Clear license of SVT-AV1
- `PATENTS.SVT-AV1` — Alliance for Open Media Patent License 1.0
- `LICENSE.SVT-AV1-fastfeat` — fastfeat license (SVT-AV1 copy)
- `LICENSE.aom` — BSD-2-Clause license of libaom (also covers SVT-AV1's
  `third_party/aom/aom_ports/x86.h`)
- `PATENTS.aom` — Alliance for Open Media Patent License 1.0
- `LICENSE.aom-fastfeat` — fastfeat license (libaom copy)
- `LICENSE.aom-x86inc.txt` — ISC notice for x86inc.asm
- `LICENSE.aom-highway` — BSD-3-Clause license text from libaom's bundled
  Highway sources (not linked in this build)

The zip also includes `LICENSE` (project license) and this
`THIRD_PARTY_NOTICES.md`.

## Trademarks

DxO and PhotoLab are trademarks of DxO Labs. AV1, AVIF and AOMedia are
trademarks or projects of the Alliance for Open Media. Other names are
trademarks of their respective owners. This is an unofficial project and is
not affiliated with, sponsored by, or endorsed by any of these organizations.
