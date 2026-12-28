// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// AVIF encoding for plavif (libavif).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common.h"

namespace pl {

// Result of a successful AVIF encode. The data and the reported metadata /
// codec choices reflect what was actually written to the file.
struct EncodeResult {
  std::vector<uint8_t> data;
  bool icc_embedded = false;
  bool exif_embedded = false;
  bool xmp_embedded = false;
  std::string encoder;      // "svt" or "aom"
  std::string subsampling;  // "4:2:0", "4:2:2", "4:4:4" or "4:0:0"
  int depth = 0;            // 8, 10 or 12
  bool lossless = false;
  // True when lossless=true was requested for 16-bit input; AV1 stores at most
  // 12 bits per channel, so the result is not bit-exact.
  bool reduced_precision = false;
};

// Encodes `img` as an AVIF still image using libavif. Returns false and fills
// `err` on failure. Non-fatal issues (skipped oversized XMP, malformed EXIF,
// SVT-AV1 fallback to libaom, ...) are appended to `warnings` when non-null.
bool EncodeAvif(const DecodedImage& img, const EncodeOptions& opt,
                EncodeResult* result, std::string* err,
                std::vector<std::string>* warnings = nullptr);

// True if the ICC profile can be embedded for the given channel count (RGB
// profiles need 3 channels, GRAY profiles need 1).
bool IsIccCompatible(const std::vector<uint8_t>& icc, int channels);

// Human-readable libavif version, e.g. "1.4.2".
std::string LibavifVersionString();

// Enabled codecs and their versions as reported by libavif, e.g.
// "aom [enc]:3.15.3, svt [enc]:4.3.1".
std::string CodecVersionsString();

}  // namespace pl
