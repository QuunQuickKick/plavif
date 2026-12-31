// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "rgb_to_yuv.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace pl {
namespace {

constexpr float kKr = 0.299f;
constexpr float kKb = 0.114f;
constexpr float kKg = 1.0f - kKr - kKb;

struct ConvertParams {
  const uint8_t* pixels = nullptr;
  size_t rgb_row_bytes = 0;
  bool src16 = false;
  int depth = 8;
  bool dst16 = false;
  uint32_t max_channel = 255;
  avifPixelFormat format = AVIF_PIXEL_FORMAT_YUV444;
  bool identity = false;
  uint8_t* y_plane = nullptr;
  uint8_t* u_plane = nullptr;
  uint8_t* v_plane = nullptr;
  size_t y_row_bytes = 0;
  size_t u_row_bytes = 0;
  size_t v_row_bytes = 0;
  uint32_t width = 0;
  uint32_t height = 0;
};

inline int ClampRound(float value, uint32_t max_channel) {
  const int rounded = (int)std::floor(value + 0.5f);
  if (rounded < 0) return 0;
  return rounded > (int)max_channel ? (int)max_channel : rounded;
}

inline void ReadRgb(const ConvertParams& p, uint32_t x, uint32_t y,
                    float* r, float* g, float* b) {
  const uint8_t* row = p.pixels + (size_t)y * p.rgb_row_bytes;
  if (p.src16) {
    const uint16_t* px = reinterpret_cast<const uint16_t*>(row) + (size_t)x * 3;
    const float scale = 65535.0f;
    *r = (float)px[0] / scale;
    *g = (float)px[1] / scale;
    *b = (float)px[2] / scale;
  } else {
    const uint8_t* px = row + (size_t)x * 3;
    const float scale = 255.0f;
    *r = (float)px[0] / scale;
    *g = (float)px[1] / scale;
    *b = (float)px[2] / scale;
  }
}

inline void RgbToYuv(const ConvertParams& p, float r, float g, float b,
                     float* y, float* u, float* v) {
  if (p.identity) {
    *y = g;
    *u = b;
    *v = r;
    return;
  }
  const float yy = (kKr * r) + (kKg * g) + (kKb * b);
  *y = yy;
  *u = (b - yy) / (2.0f * (1.0f - kKb));
  *v = (r - yy) / (2.0f * (1.0f - kKr));
}

inline uint32_t YToUnorm(const ConvertParams& p, float v) {
  return (uint32_t)ClampRound(v * (float)p.max_channel, p.max_channel);
}

inline uint32_t UVToUnorm(const ConvertParams& p, float v) {
  if (p.identity) {
    return (uint32_t)ClampRound(v * (float)p.max_channel, p.max_channel);
  }
  const float bias = (float)(1u << (p.depth - 1));
  return (uint32_t)ClampRound(v * (float)p.max_channel + bias, p.max_channel);
}

inline void StoreSample(uint8_t* row, uint32_t x, bool dst16, uint32_t v) {
  if (dst16) {
    reinterpret_cast<uint16_t*>(row)[x] = (uint16_t)v;
  } else {
    row[x] = (uint8_t)v;
  }
}

void ConvertBand(const ConvertParams& p, uint32_t band_begin,
                 uint32_t band_end) {
  for (uint32_t band = band_begin; band < band_end; ++band) {
    const uint32_t outer_j = band * 2;
    if (outer_j >= p.height) break;
    const uint32_t block_h =
        (outer_j + 1 >= p.height) ? 1u : 2u;
    for (uint32_t outer_i = 0; outer_i < p.width; outer_i += 2) {
      const uint32_t block_w =
          (outer_i + 1 >= p.width) ? 1u : 2u;
      float yv[2][2], uv[2][2], vv[2][2];
      for (uint32_t bj = 0; bj < block_h; ++bj) {
        for (uint32_t bi = 0; bi < block_w; ++bi) {
          const uint32_t x = outer_i + bi;
          const uint32_t y = outer_j + bj;
          float r, g, b;
          ReadRgb(p, x, y, &r, &g, &b);
          RgbToYuv(p, r, g, b, &yv[bi][bj], &uv[bi][bj], &vv[bi][bj]);
          StoreSample(p.y_plane + (size_t)y * p.y_row_bytes, x, p.dst16,
                      YToUnorm(p, yv[bi][bj]));
          if (p.format == AVIF_PIXEL_FORMAT_YUV444) {
            StoreSample(p.u_plane + (size_t)y * p.u_row_bytes, x, p.dst16,
                        UVToUnorm(p, uv[bi][bj]));
            StoreSample(p.v_plane + (size_t)y * p.v_row_bytes, x, p.dst16,
                        UVToUnorm(p, vv[bi][bj]));
          }
        }
      }
      if (p.format == AVIF_PIXEL_FORMAT_YUV420) {
        float sum_u = 0.0f, sum_v = 0.0f;
        for (uint32_t bj = 0; bj < block_h; ++bj) {
          for (uint32_t bi = 0; bi < block_w; ++bi) {
            sum_u += uv[bi][bj];
            sum_v += vv[bi][bj];
          }
        }
        const float samples = (float)(block_w * block_h);
        const uint32_t cx = outer_i >> 1;
        const uint32_t cy = outer_j >> 1;
        StoreSample(p.u_plane + (size_t)cy * p.u_row_bytes, cx, p.dst16,
                    UVToUnorm(p, sum_u / samples));
        StoreSample(p.v_plane + (size_t)cy * p.v_row_bytes, cx, p.dst16,
                    UVToUnorm(p, sum_v / samples));
      } else if (p.format == AVIF_PIXEL_FORMAT_YUV422) {
        const uint32_t cx = outer_i >> 1;
        for (uint32_t bj = 0; bj < block_h; ++bj) {
          float sum_u = 0.0f, sum_v = 0.0f;
          for (uint32_t bi = 0; bi < block_w; ++bi) {
            sum_u += uv[bi][bj];
            sum_v += vv[bi][bj];
          }
          const float samples = (float)block_w;
          const uint32_t y = outer_j + bj;
          StoreSample(p.u_plane + (size_t)y * p.u_row_bytes, cx, p.dst16,
                      UVToUnorm(p, sum_u / samples));
          StoreSample(p.v_plane + (size_t)y * p.v_row_bytes, cx, p.dst16,
                      UVToUnorm(p, sum_v / samples));
        }
      }
    }
  }
}

}  // namespace

bool IsParallelRgbToYuvSupported(const avifImage* image,
                                 const DecodedImage& img) {
  if (!image || img.channels != 3 || img.pixels.empty()) return false;
  if (img.width == 0 || img.height == 0) return false;
  if (image->width != img.width || image->height != img.height) return false;
  const size_t expected_bytes =
      (size_t)img.width * 3u * (img.is_16bit ? 2u : 1u) * img.height;
  if (img.pixels.size() < expected_bytes) return false;
  if (image->yuvRange != AVIF_RANGE_FULL) return false;
  if (image->depth != 8 && image->depth != 10 && image->depth != 12) {
    return false;
  }
  if (image->yuvFormat != AVIF_PIXEL_FORMAT_YUV444 &&
      image->yuvFormat != AVIF_PIXEL_FORMAT_YUV422 &&
      image->yuvFormat != AVIF_PIXEL_FORMAT_YUV420) {
    return false;
  }
  if (image->matrixCoefficients != AVIF_MATRIX_COEFFICIENTS_IDENTITY &&
      image->matrixCoefficients != AVIF_MATRIX_COEFFICIENTS_BT601) {
    return false;
  }
  if (image->matrixCoefficients == AVIF_MATRIX_COEFFICIENTS_IDENTITY &&
      image->yuvFormat != AVIF_PIXEL_FORMAT_YUV444) {
    return false;
  }
  return true;
}

bool ConvertRgbToYuvParallel(const DecodedImage& img, avifImage* image,
                             int threads, std::string* err) {
  if (!IsParallelRgbToYuvSupported(image, img)) {
    if (err) *err = "unsupported RGB-to-YUV conversion parameters";
    return false;
  }
  const avifResult alloc = avifImageAllocatePlanes(image, AVIF_PLANES_YUV);
  if (alloc != AVIF_RESULT_OK) {
    if (err) *err = "avifImageAllocatePlanes failed";
    return false;
  }
  if (!image->yuvPlanes[AVIF_CHAN_Y] || !image->yuvPlanes[AVIF_CHAN_U] ||
      !image->yuvPlanes[AVIF_CHAN_V] || image->yuvRowBytes[AVIF_CHAN_Y] == 0 ||
      image->yuvRowBytes[AVIF_CHAN_U] == 0 ||
      image->yuvRowBytes[AVIF_CHAN_V] == 0) {
    if (err) *err = "invalid YUV plane allocation";
    return false;
  }
  ConvertParams p;
  p.pixels = img.pixels.data();
  p.src16 = img.is_16bit;
  p.rgb_row_bytes = (size_t)img.width * 3u * (img.is_16bit ? 2u : 1u);
  if (img.pixels.size() < p.rgb_row_bytes * img.height) {
    if (err) *err = "pixel buffer is smaller than expected";
    return false;
  }
  p.depth = image->depth;
  p.dst16 = image->depth > 8;
  p.max_channel = (1u << image->depth) - 1u;
  p.format = image->yuvFormat;
  p.identity =
      image->matrixCoefficients == AVIF_MATRIX_COEFFICIENTS_IDENTITY;
  p.width = image->width;
  p.height = image->height;
  p.y_plane = image->yuvPlanes[AVIF_CHAN_Y];
  p.u_plane = image->yuvPlanes[AVIF_CHAN_U];
  p.v_plane = image->yuvPlanes[AVIF_CHAN_V];
  p.y_row_bytes = image->yuvRowBytes[AVIF_CHAN_Y];
  p.u_row_bytes = image->yuvRowBytes[AVIF_CHAN_U];
  p.v_row_bytes = image->yuvRowBytes[AVIF_CHAN_V];

  const uint32_t total_bands = (p.height + 1u) / 2u;
  const size_t worker_count = (size_t)std::max(1, threads);
  const uint32_t workers =
      (uint32_t)std::min<size_t>(worker_count, total_bands);
  std::vector<std::thread> pool;
  pool.reserve(workers > 0 ? workers - 1 : 0);
  bool ok = true;
  try {
    for (uint32_t w = 1; w < workers; ++w) {
      const uint32_t begin = (uint32_t)((uint64_t)total_bands * w / workers);
      const uint32_t end =
          (uint32_t)((uint64_t)total_bands * (w + 1) / workers);
      pool.emplace_back([&p, begin, end]() { ConvertBand(p, begin, end); });
    }
    ConvertBand(p, 0, (uint32_t)((uint64_t)total_bands / workers));
  } catch (...) {
    ok = false;
  }
  for (auto& t : pool) t.join();
  if (!ok) {
    if (err) *err = "cannot create RGB-to-YUV worker thread";
    return false;
  }
  return true;
}

}  // namespace pl
