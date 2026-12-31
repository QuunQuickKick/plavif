// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Parallel full-range RGB -> YUV conversion for still images. The math
// follows ITU-T H.273 / BT.601 full-range conversion and matches libavif's
// built-in conversion; this module is implemented independently for plavif.
#pragma once

#include <string>

#include "avif/avif.h"
#include "common.h"

namespace pl {

// Returns false only on allocation/argument failure. Callers must check
// IsParallelRgbToYuvSupported() first.
bool ConvertRgbToYuvParallel(const DecodedImage& img, avifImage* image,
                             int threads, std::string* err);

bool IsParallelRgbToYuvSupported(const avifImage* image,
                                 const DecodedImage& img);

}  // namespace pl
