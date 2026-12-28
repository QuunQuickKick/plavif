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

namespace pl {

// Maximum ICC profile size accepted from source files (about 16 MiB, the
// same upper bound as the other pltools front-ends).
constexpr size_t kMaxIccBytes = 255u * (65533u - 12u - 2u);

// Maximum XMP packet size that is read from source files or embedded in the
// AVIF file. Larger packets are skipped with a warning.
constexpr size_t kMaxXmpBytes = 16u << 20;  // 16 MiB

struct DecodedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  bool is_16bit = false;
  int channels = 3;  // 3 = RGB, 1 = grayscale
  std::vector<uint8_t> pixels;  // tightly packed rows, native endian
  std::vector<uint8_t> icc;     // raw ICC profile bytes (may be empty)
  std::vector<uint8_t> exif;    // APP1 payload including "Exif\0\0" (may be empty)
  std::vector<uint8_t> xmp;     // raw XMP packet bytes (may be empty)
  std::wstring format;          // human readable, e.g. "TIFF 16-bit RGB"
};

// AV1 encoder selection. `kAuto` uses SVT-AV1 for 3-channel lossy images and
// libaom for grayscale/lossless images, with a libaom fallback if SVT-AV1
// fails.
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
  int effort = 6;    // 1..10, higher = slower/smaller
  AvifEncoderChoice encoder = AvifEncoderChoice::kAuto;
  AvifSubsampling subsampling = AvifSubsampling::k420;
  int depth = 0;    // 0 = auto (8-bit, or 10-bit for 16-bit input), else 8/10/12
  int threads = 0;  // 0 = auto, otherwise worker thread count
  bool keep_exif = true;
  bool keep_icc = true;
  bool keep_xmp = true;
};

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::wstring Trim(const std::wstring& s);
std::wstring ToLower(const std::wstring& s);
bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);
bool ParseBool(const std::wstring& s, bool* out);
bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* data,
                   size_t max_size);
// Reads at most `max_size` bytes from the beginning of the file. Useful for
// scanning JPEG/PNG headers without loading multi-hundred-megabyte files.
bool ReadFilePrefix(const std::wstring& path, size_t max_size,
                    std::vector<uint8_t>* data);
// Reads exactly `size` bytes at `offset` from the file. Returns false on any
// I/O error or if the file does not contain the full range.
bool ReadFileRange(const std::wstring& path, uint64_t offset, size_t size,
                   std::vector<uint8_t>* data);

}  // namespace pl
