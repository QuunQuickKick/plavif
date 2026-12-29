// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "encode.h"

#include <avif/avif.h>
#include <svt-av1/EbSvtAv1Enc.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include "pl/exif.h"

namespace pl {
namespace {

constexpr int kMaxThreads = 256;

// SVT-AV1 writes a banner and tuning messages to stderr by default. plavif is
// a GUI-subsystem tool with its own logging, so route SVT-AV1 logs to a no-op
// callback. This is a global setting and must be installed before any SVT-AV1
// encoder handle is created.
void SilentSvtLog(void*, SvtAv1LogLevel, const char*, const char*, va_list) {}

void SilenceSvtLogging() {
  static std::once_flag once;
  std::call_once(once, [] { svt_av1_set_log_callback(SilentSvtLog, nullptr); });
}
constexpr int kMaxQuality = AVIF_QUALITY_BEST;
constexpr int kMinQuality = AVIF_QUALITY_WORST;

struct ImageDeleter {
  void operator()(avifImage* image) const { avifImageDestroy(image); }
};

struct EncoderDeleter {
  void operator()(avifEncoder* encoder) const { avifEncoderDestroy(encoder); }
};

std::string ResultMessage(const char* what, avifResult result,
                          const avifDiagnostics* diag = nullptr) {
  std::string msg = what;
  msg += ": ";
  msg += avifResultToString(result);
  if (diag && diag->error[0] != '\0') {
    msg += " (";
    msg += diag->error;
    msg += ")";
  }
  return msg;
}

// Writes the Exif orientation as HEIF irot/imir properties. The mapping matches
// libavif's avifImageSetMetadataExif(), but is applied independently so that
// the orientation is kept even when EXIF metadata is not embedded.
void ApplyOrientation(avifImage* image, uint8_t orientation) {
  const avifTransformFlags other =
      image->transformFlags & ~(AVIF_TRANSFORM_IROT | AVIF_TRANSFORM_IMIR);
  image->irot.angle = 0;
  image->imir.axis = 0;
  switch (orientation) {
    case 2:
      image->transformFlags = other | AVIF_TRANSFORM_IMIR;
      image->imir.axis = 1;
      break;
    case 3:
      image->transformFlags = other | AVIF_TRANSFORM_IROT;
      image->irot.angle = 2;
      break;
    case 4:
      image->transformFlags = other | AVIF_TRANSFORM_IMIR;
      image->imir.axis = 0;
      break;
    case 5:
      image->transformFlags = other | AVIF_TRANSFORM_IROT | AVIF_TRANSFORM_IMIR;
      image->irot.angle = 1;
      image->imir.axis = 0;
      break;
    case 6:
      image->transformFlags = other | AVIF_TRANSFORM_IROT;
      image->irot.angle = 3;
      break;
    case 7:
      image->transformFlags = other | AVIF_TRANSFORM_IROT | AVIF_TRANSFORM_IMIR;
      image->irot.angle = 3;
      image->imir.axis = 0;
      break;
    case 8:
      image->transformFlags = other | AVIF_TRANSFORM_IROT;
      image->irot.angle = 1;
      break;
    default:
      image->transformFlags = other;
      break;
  }
}

const char* SubsamplingLabel(avifPixelFormat format) {
  switch (format) {
    case AVIF_PIXEL_FORMAT_YUV444:
      return "4:4:4";
    case AVIF_PIXEL_FORMAT_YUV422:
      return "4:2:2";
    case AVIF_PIXEL_FORMAT_YUV420:
      return "4:2:0";
    case AVIF_PIXEL_FORMAT_YUV400:
      return "4:0:0";
    default:
      return "unknown";
  }
}

// Fills the Y plane of a monochrome image directly from 8/16-bit grayscale
// pixels, rescaling to the output bit depth with rounding.
bool FillMonochromeY(const DecodedImage& img, int depth, avifImage* image,
                     std::string* err) {
  const avifResult alloc = avifImageAllocatePlanes(image, AVIF_PLANES_YUV);
  if (alloc != AVIF_RESULT_OK) {
    *err = ResultMessage("avifImageAllocatePlanes failed", alloc);
    return false;
  }
  const bool src16 = img.is_16bit;
  const uint32_t src_max = src16 ? 65535u : 255u;
  const uint32_t dst_max = (1u << depth) - 1u;
  const size_t src_row = (size_t)img.width * (src16 ? 2 : 1);
  const uint32_t dst_row = image->yuvRowBytes[AVIF_CHAN_Y];
  const bool dst16 = depth > 8;
  for (uint32_t y = 0; y < img.height; ++y) {
    const uint8_t* s = img.pixels.data() + (size_t)y * src_row;
    uint8_t* d = image->yuvPlanes[AVIF_CHAN_Y] + (size_t)y * dst_row;
    if (src16) {
      const uint16_t* s16 = reinterpret_cast<const uint16_t*>(s);
      for (uint32_t x = 0; x < img.width; ++x) {
        const uint32_t v =
            (uint32_t)(((uint64_t)s16[x] * dst_max + src_max / 2) / src_max);
        if (dst16) {
          reinterpret_cast<uint16_t*>(d)[x] = (uint16_t)v;
        } else {
          d[x] = (uint8_t)v;
        }
      }
    } else {
      for (uint32_t x = 0; x < img.width; ++x) {
        const uint32_t v =
            (uint32_t)(((uint64_t)s[x] * dst_max + src_max / 2) / src_max);
        if (dst16) {
          reinterpret_cast<uint16_t*>(d)[x] = (uint16_t)v;
        } else {
          d[x] = (uint8_t)v;
        }
      }
    }
  }
  return true;
}

struct EncodeParams {
  int depth = 8;
  avifPixelFormat format = AVIF_PIXEL_FORMAT_YUV420;
  bool mono = false;
  bool lossless = false;
  bool have_icc = false;
  bool use_exif = false;
  std::vector<uint8_t> exif_tiff;
  bool use_xmp = false;
};

struct Attempt {
  avifResult result = AVIF_RESULT_OK;
  std::string error;
};

Attempt RunAttempt(const DecodedImage& img, const EncodeOptions& opt,
                   const EncodeParams& p, avifCodecChoice codec,
                   std::vector<uint8_t>* out) {
  Attempt attempt;

  std::unique_ptr<avifImage, ImageDeleter> image(
      avifImageCreate(img.width, img.height, (uint32_t)p.depth, p.format));
  if (!image) {
    attempt.result = AVIF_RESULT_OUT_OF_MEMORY;
    attempt.error = "avifImageCreate failed (out of memory)";
    return attempt;
  }
  image->yuvRange = AVIF_RANGE_FULL;
  image->yuvChromaSamplePosition = AVIF_CHROMA_SAMPLE_POSITION_UNKNOWN;

  // With an embedded ICC profile the CICP primaries/transfer are left
  // unspecified (like avifenc). Without one, tag the image as sRGB.
  image->colorPrimaries = static_cast<avifColorPrimaries>(
      p.have_icc ? AVIF_COLOR_PRIMARIES_UNSPECIFIED
                 : AVIF_COLOR_PRIMARIES_BT709);
  image->transferCharacteristics = static_cast<avifTransferCharacteristics>(
      p.have_icc ? AVIF_TRANSFER_CHARACTERISTICS_UNSPECIFIED
                 : AVIF_TRANSFER_CHARACTERISTICS_SRGB);
  if (p.lossless && !p.mono) {
    image->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;
  } else {
    image->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
  }

  if (p.have_icc) {
    const avifResult r =
        avifImageSetProfileICC(image.get(), img.icc.data(), img.icc.size());
    if (r != AVIF_RESULT_OK) {
      attempt.result = r;
      attempt.error = ResultMessage("avifImageSetProfileICC failed", r);
      return attempt;
    }
  }
  if (p.use_exif) {
    const avifResult r = avifImageSetMetadataExif(
        image.get(), p.exif_tiff.data(), p.exif_tiff.size());
    if (r != AVIF_RESULT_OK) {
      attempt.result = r;
      attempt.error = ResultMessage("avifImageSetMetadataExif failed", r);
      return attempt;
    }
  }
  ApplyOrientation(image.get(), ExifOrientation(img.exif));
  if (p.use_xmp) {
    const avifResult r =
        avifImageSetMetadataXMP(image.get(), img.xmp.data(), img.xmp.size());
    if (r != AVIF_RESULT_OK) {
      attempt.result = r;
      attempt.error = ResultMessage("avifImageSetMetadataXMP failed", r);
      return attempt;
    }
  }

  // Pixel conversion.
  if (p.mono) {
    if (!FillMonochromeY(img, p.depth, image.get(), &attempt.error)) {
      attempt.result = AVIF_RESULT_UNKNOWN_ERROR;
      return attempt;
    }
  } else {
    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, image.get());
    rgb.depth = img.is_16bit ? 16 : 8;
    rgb.format = AVIF_RGB_FORMAT_RGB;
    rgb.pixels = const_cast<uint8_t*>(img.pixels.data());
    rgb.rowBytes = img.width * 3u * (img.is_16bit ? 2u : 1u);
    const avifResult r = avifImageRGBToYUV(image.get(), &rgb);
    if (r != AVIF_RESULT_OK) {
      attempt.result = r;
      attempt.error = ResultMessage("avifImageRGBToYUV failed", r);
      return attempt;
    }
  }

  const int effort = std::clamp(opt.effort, 1, 10);
  const int quality = p.lossless ? kMaxQuality
                                 : std::clamp(opt.quality, kMinQuality, kMaxQuality);
  int threads = opt.threads;
  if (threads <= 0) {
    const unsigned hw = std::thread::hardware_concurrency();
    threads = hw > 0 ? (int)hw : 1;
  }
  threads = std::clamp(threads, 1, kMaxThreads);

  std::unique_ptr<avifEncoder, EncoderDeleter> encoder(avifEncoderCreate());
  if (!encoder) {
    attempt.result = AVIF_RESULT_OUT_OF_MEMORY;
    attempt.error = "avifEncoderCreate failed (out of memory)";
    return attempt;
  }
  encoder->codecChoice = codec;
  encoder->speed = 11 - effort;  // effort 1 = fastest, 10 = slowest
  encoder->quality = quality;
  encoder->qualityAlpha = quality;
  encoder->maxThreads = threads;
  encoder->autoTiling = AVIF_TRUE;

  avifResult r =
      avifEncoderAddImage(encoder.get(), image.get(), 1,
                          AVIF_ADD_IMAGE_FLAG_SINGLE);
  if (r != AVIF_RESULT_OK) {
    attempt.result = r;
    attempt.error = ResultMessage("avifEncoderAddImage failed", r,
                                  &encoder->diag);
    return attempt;
  }
  avifRWData data = AVIF_DATA_EMPTY;
  r = avifEncoderFinish(encoder.get(), &data);
  if (r != AVIF_RESULT_OK) {
    attempt.result = r;
    attempt.error = ResultMessage("avifEncoderFinish failed", r,
                                  &encoder->diag);
    avifRWDataFree(&data);
    return attempt;
  }
  out->assign(data.data, data.data + data.size);
  avifRWDataFree(&data);
  attempt.result = AVIF_RESULT_OK;
  return attempt;
}

}  // namespace

bool IsIccCompatible(const std::vector<uint8_t>& icc, int channels) {
  if (icc.size() < 128 || icc.size() > kMaxIccBytes) return false;
  if (memcmp(icc.data() + 36, "acsp", 4) != 0) return false;
  const uint8_t* cs = icc.data() + 16;  // data colour space signature
  if (channels == 1) return memcmp(cs, "GRAY", 4) == 0;
  if (channels == 3) return memcmp(cs, "RGB ", 4) == 0;
  return false;
}

std::string LibavifVersionString() {
  char buf[32];
  snprintf(buf, sizeof(buf), "%d.%d.%d", AVIF_VERSION_MAJOR,
           AVIF_VERSION_MINOR, AVIF_VERSION_PATCH);
  return buf;
}

std::string CodecVersionsString() {
  char buf[256] = {0};
  avifCodecVersions(buf);
  return buf;
}

bool EncodeAvif(const DecodedImage& img, const EncodeOptions& opt,
                EncodeResult* result, std::string* err,
                std::vector<std::string>* warnings) {
  *result = EncodeResult{};
  SilenceSvtLogging();
  if (img.width == 0 || img.height == 0 || img.pixels.empty()) {
    *err = "empty image";
    return false;
  }
  if (img.channels != 1 && img.channels != 3) {
    *err = "unsupported channel count";
    return false;
  }
  if (opt.depth != 0 && opt.depth != 8 && opt.depth != 10 && opt.depth != 12) {
    *err = "invalid output depth";
    return false;
  }
  if (opt.quality < kMinQuality || opt.quality > kMaxQuality) {
    *err = "invalid quality value";
    return false;
  }
  const size_t bytes_per_sample = img.is_16bit ? 2 : 1;
  const size_t row_bytes =
      (size_t)img.width * img.channels * bytes_per_sample;
  if (img.pixels.size() < row_bytes * img.height) {
    *err = "pixel buffer is smaller than expected";
    return false;
  }

  const bool mono = img.channels == 1;
  const bool lossless = opt.lossless;

  // Chroma subsampling. 4:0:0 is only valid for grayscale input; grayscale
  // input is always encoded as monochrome (4:0:0).
  avifPixelFormat format = AVIF_PIXEL_FORMAT_YUV420;
  if (mono) {
    format = AVIF_PIXEL_FORMAT_YUV400;
  } else if (lossless) {
    format = AVIF_PIXEL_FORMAT_YUV444;
  } else {
    switch (opt.subsampling) {
      case AvifSubsampling::kAuto:
      case AvifSubsampling::k420:
        format = AVIF_PIXEL_FORMAT_YUV420;
        break;
      case AvifSubsampling::k422:
        format = AVIF_PIXEL_FORMAT_YUV422;
        break;
      case AvifSubsampling::k444:
        format = AVIF_PIXEL_FORMAT_YUV444;
        break;
      case AvifSubsampling::k400:
        *err = "subsampling 400 is only valid for grayscale images";
        return false;
    }
  }

  // Output depth: lossless keeps the source precision (8-bit -> 8-bit,
  // 16-bit -> 12-bit, the AV1 maximum). Lossy defaults to 8-bit for 8-bit
  // input and 10-bit for 16-bit input.
  int depth = 0;
  if (lossless) {
    depth = img.is_16bit ? 12 : 8;
  } else if (opt.depth != 0) {
    depth = opt.depth;
  } else {
    depth = img.is_16bit ? 10 : 8;
  }

  EncodeParams p;
  p.depth = depth;
  p.format = format;
  p.mono = mono;
  p.lossless = lossless;
  p.have_icc = opt.keep_icc && IsIccCompatible(img.icc, img.channels);

  // EXIF: img.exif is an APP1 payload ("Exif\0\0" + TIFF). libavif expects the
  // TIFF payload (it writes the HEIF 4-byte header offset itself).
  if (opt.keep_exif && img.exif.size() > 6 &&
      memcmp(img.exif.data(), "Exif\0\0", 6) == 0) {
    const uint8_t* t = img.exif.data() + 6;
    const size_t n = img.exif.size() - 6;
    const bool tiff_ok =
        n >= 8 &&
        ((t[0] == 'I' && t[1] == 'I' && t[2] == 42 && t[3] == 0) ||
         (t[0] == 'M' && t[1] == 'M' && t[2] == 0 && t[3] == 42));
    if (tiff_ok) {
      p.use_exif = true;
      p.exif_tiff.assign(t, t + n);
    } else if (warnings) {
      warnings->push_back("EXIF metadata is malformed; EXIF was skipped");
    }
  }

  if (opt.keep_xmp && !img.xmp.empty()) {
    if (img.xmp.size() <= kMaxXmpBytes) {
      p.use_xmp = true;
    } else if (warnings) {
      warnings->push_back("XMP data is too large; XMP was skipped");
    }
  }

  if (lossless && img.is_16bit) {
    result->reduced_precision = true;
    if (warnings) {
      warnings->push_back(
          "16-bit input is stored at 12-bit in AVIF; lossless is not "
          "bit-exact");
    }
  }

  // Encoder selection. In auto mode, grayscale and lossless use libaom and
  // color lossy images use SVT-AV1 with a libaom fallback.
  avifCodecChoice first = AVIF_CODEC_CHOICE_AOM;
  avifCodecChoice second = AVIF_CODEC_CHOICE_AUTO;
  bool allow_fallback = false;
  switch (opt.encoder) {
    case AvifEncoderChoice::kAuto:
      if (mono || lossless) {
        first = AVIF_CODEC_CHOICE_AOM;
      } else {
        first = AVIF_CODEC_CHOICE_SVT;
        second = AVIF_CODEC_CHOICE_AOM;
        allow_fallback = true;
      }
      break;
    case AvifEncoderChoice::kSvt:
      if (mono) {
        *err =
            "SVT-AV1 does not support grayscale AVIF; use encoder=aom";
        return false;
      }
      first = AVIF_CODEC_CHOICE_SVT;
      break;
    case AvifEncoderChoice::kAom:
      first = AVIF_CODEC_CHOICE_AOM;
      break;
  }

  auto run_with_exif_retry = [&](avifCodecChoice codec,
                                 Attempt* attempt) -> std::vector<uint8_t> {
    std::vector<uint8_t> data;
    *attempt = RunAttempt(img, opt, p, codec, &data);
    if (attempt->result == AVIF_RESULT_INVALID_EXIF_PAYLOAD && p.use_exif) {
      p.use_exif = false;
      if (warnings) {
        warnings->push_back(
            "EXIF metadata was rejected by libavif; EXIF was skipped");
      }
      data.clear();
      *attempt = RunAttempt(img, opt, p, codec, &data);
    }
    return data;
  };

  Attempt attempt;
  std::vector<uint8_t> data = run_with_exif_retry(first, &attempt);
  avifCodecChoice used = first;
  if (attempt.result != AVIF_RESULT_OK && allow_fallback) {
    if (warnings) {
      warnings->push_back("SVT-AV1 encoding failed (" + attempt.error +
                          "); retried with libaom");
    }
    Attempt second_attempt;
    data = run_with_exif_retry(second, &second_attempt);
    if (second_attempt.result != AVIF_RESULT_OK) {
      *err = "SVT-AV1: " + attempt.error + "; libaom: " + second_attempt.error;
      return false;
    }
    attempt = second_attempt;
    used = second;
  }
  if (attempt.result != AVIF_RESULT_OK) {
    *err = attempt.error;
    return false;
  }

  result->data = std::move(data);
  result->icc_embedded = p.have_icc;
  result->exif_embedded = p.use_exif;
  result->xmp_embedded = p.use_xmp;
  result->encoder = (used == AVIF_CODEC_CHOICE_SVT) ? "svt" : "aom";
  result->subsampling = SubsamplingLabel(format);
  result->depth = depth;
  result->lossless = lossless;
  return true;
}

}  // namespace pl
