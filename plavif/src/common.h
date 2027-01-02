// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Shared helpers for plavif (PhotoLab + libavif wrapper).
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Generic helpers, file limits and wide/UTF-8 conversions come from the
// canonical pltools common core.
#include "pl/file_io.h"
#include "pl/image.h"
#include "pl/text.h"

namespace pl {

// AV1 encoder selection. `kAuto` uses SVT-AV1 for 4:2:0 8/10-bit color lossy
// images and libaom for everything else (grayscale, lossless, 4:2:2/4:4:4,
// 12-bit), with a libaom fallback if SVT-AV1 fails.
enum class AvifEncoderChoice { kAuto, kSvt, kAom };

// AVIF chroma subsampling. `kAuto` means 4:2:0 for 3-channel images and 4:0:0
// for grayscale images.
enum class AvifSubsampling { kAuto, k420, k422, k444, k400 };

struct EncodeOptions {
  // Pixel-lossless AVIF requires `lossless = true` (AV1 quantizer 0, 4:4:4
  // and identity matrix). `quality == 100` alone only selects quantizer 0 and
  // is still lossy when chroma subsampling is used.
  bool lossless = false;
  int quality = 80;  // 0..100
  int effort = 5;    // 1..10, higher = slower/smaller
  AvifEncoderChoice encoder = AvifEncoderChoice::kAuto;
  AvifSubsampling subsampling = AvifSubsampling::k420;
  int depth = 0;    // 0 = auto (8-bit, or 10-bit for 16-bit input), else 8/10/12
  int threads = 0;  // 0 = auto, otherwise worker thread count
  bool keep_exif = true;
  bool keep_icc = true;
  bool keep_xmp = true;
};

}  // namespace pl
