// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// plavif: DxO PhotoLab friendly AVIF (libavif) front-end.
//
// PhotoLab's "Export to application" renders the selected images (typically
// 16-bit TIFF or PNG) and launches this executable with the temporary file
// paths. plavif decodes them through Windows Imaging Component (TIFF, PNG,
// JPEG, ...), keeps the embedded ICC profile and EXIF/XMP metadata, and
// encodes the result with libavif (SVT-AV1 / libaom).

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "encode.h"
#include "pl/exif.h"
#include "pl/atomic_write.h"
#include "pl/console.h"
#include "pl/job.h"
#include "pl/path.h"
#include "pl/progress_window.h"
#include "pl/wic.h"

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

#ifndef PLAVIF_VERSION
#define PLAVIF_VERSION "0.1.0"
#endif
#define PL_WIDEN_IMPL(x) L##x
#define PL_WIDEN(x) PL_WIDEN_IMPL(x)

namespace {

const wchar_t* kToolName = L"plavif";
const wchar_t* kVersionW = PL_WIDEN(PLAVIF_VERSION);

using pl::AddSuffixUnique;
using pl::AnalyzeName;
using pl::ExeDir;
using pl::ExpandEnv;
using pl::FileExists;
using pl::HumanSize;
using pl::InsertCounter;
using pl::IsValidNameSuffix;
using pl::NameInfo;
using pl::NormalizeSuffixes;
using pl::Output;
using pl::ParseIntRange;
using pl::PathsEquivalent;
using pl::ReadTextFile;
using pl::SplitSuffixList;
using pl::WriteFileAtomic;
using pl::WriteResult;

struct Config {
  pl::EncodeOptions enc;
  std::wstring outdir;  // empty = next to input
  std::wstring suffix = L"_avif";
  // Suffixes that identify PhotoLab intermediate files (matched
  // case-insensitively at the end of the file stem, before the extension).
  // Configurable via `temp_suffixes` in plavif.ini for compatibility with
  // other PhotoLab versions.
  std::vector<std::wstring> temp_suffixes = {L"_openWith", L"_DxO"};
  bool overwrite = true;
  bool delete_temp = true;
  bool log = true;
  bool gui_errors = true;
  bool progress = true;
  bool quiet = false;
  bool verbose = false;
  // Number of input files processed concurrently. 0 = automatic, 1 = sequential.
  int jobs = 0;
};

constexpr size_t kMaxAutoJobs = 4;

size_t ResolveJobCount(int configured, size_t input_count,
                       int configured_threads) {
  if (input_count == 0) return 0;
  size_t cores = (size_t)std::thread::hardware_concurrency();
  if (cores == 0) cores = 1;
  size_t jobs = 0;
  if (configured > 0) {
    jobs = (size_t)configured;
  } else if (configured_threads > 0) {
    jobs = std::max<size_t>(1, cores / (size_t)configured_threads);
    jobs = std::min(jobs, kMaxAutoJobs);
  } else {
    jobs = std::min(cores, kMaxAutoJobs);
  }
  if (jobs > 256) jobs = 256;
  return std::min(jobs, input_count);
}

int PerJobThreads(int configured_threads, size_t jobs) {
  if (configured_threads > 0) return configured_threads;
  if (jobs <= 1) return 0;  // preserve the automatic encoder default
  size_t cores = (size_t)std::thread::hardware_concurrency();
  if (cores == 0) cores = 1;
  const size_t per_job = std::max<size_t>(1, cores / jobs);
  return (int)std::min<size_t>(per_job, 256);
}

// ---------------------------------------------------------------------------
// Help / version
// ---------------------------------------------------------------------------

void PrintHelp(Output* out) {
  out->Raw(
      std::wstring(L"plavif ") + kVersionW +
      L" - encode images to AVIF with libavif (DxO PhotoLab friendly)\r\n"
      L"\r\n"
      L"Usage: plavif.exe [OPTIONS] INPUT [INPUT...]\r\n"
      L"\r\n"
      L"INPUT may be TIFF (8/16-bit), PNG (8/16-bit), JPEG, BMP or GIF.\r\n"
      L"PhotoLab's intermediate files (suffixes configured via 'temp_suffixes' in\r\n"
      L"plavif.ini; default: '*_DxO.*' and '*_openWith.*') are detected\r\n"
      L"automatically: the suffix is stripped for the output name and the\r\n"
      L"intermediate file is deleted after a successful encode (configurable\r\n"
      L"with delete_temp / --keep-temp).\r\n"
      L"\r\n"
      L"Encoding options (override plavif.ini next to the exe):\r\n"
      L"  -q, --quality N        Quality 0..100, higher = better (default 80).\r\n"
      L"                         100 only selects the lossless quantizer; use\r\n"
      L"                         --lossless for pixel-lossless output.\r\n"
      L"      --lossless         Pixel-lossless (4:4:4, identity matrix, quantizer 0).\r\n"
      L"                         16-bit input is stored at 12-bit, so it is not bit-exact.\r\n"
      L"  -e, --effort N         Encoder effort 1..10, higher = slower/smaller (default 5)\r\n"
      L"      --encoder NAME     AV1 encoder: auto (default), svt or aom\r\n"
      L"      --subsampling FMT  Chroma format: 420 (default), 444, 422, 400 (grayscale\r\n"
      L"                         input only) or auto\r\n"
      L"      --depth N          Output depth: 8, 10, 12 or auto (default: 8 for 8-bit\r\n"
      L"                         input, 10 for 16-bit input)\r\n"
      L"  -j, --threads N        Worker threads, 0 = auto (default 0)\r\n"
      L"      --no-exif          Do not copy EXIF metadata (orientation is kept)\r\n"
      L"      --no-icc           Do not embed the ICC profile\r\n"
      L"      --no-xmp           Do not copy XMP metadata\r\n"
      L"\r\n"
      L"Output options:\r\n"
      L"  -o, --out DIR          Output directory (default: same folder as INPUT)\r\n"
      L"      --suffix STR       Suffix added to the base name (default: _avif)\r\n"
      L"      --overwrite        Overwrite existing output files (default)\r\n"
      L"      --no-overwrite     Choose a unique name instead of overwriting\r\n"
      L"      --delete-temp      Delete intermediate inputs (temp_suffixes) after success (default)\r\n"
      L"      --keep-temp        Keep the PhotoLab intermediate input files\r\n"
      L"      --temp-suffix STR  Also treat files ending in STR as intermediate (repeatable)\r\n"
      L"\r\n"
      L"Other options:\r\n"
      L"      --config PATH      Use a specific ini file instead of plavif.ini\r\n"
      L"      --quiet            Suppress per-file progress output\r\n"
      L"      --verbose          Print extra details\r\n"
      L"      --no-gui           Never show a message box on errors\r\n"
      L"      --no-progress      Do not show the progress bar (shown for 2+ inputs in a console)\r\n"
      L"      --jobs N           Input files processed concurrently (0 = auto, default 0)\r\n"
      L"  -h, --help             Show this help\r\n"
      L"      --version          Show version information\r\n"
      L"\r\n"
      L"Examples:\r\n"
      L"  plavif.exe NZ6_1222_DxO.tif                  -> NZ6_1222_avif.avif\r\n"
      L"  plavif.exe IMG_0001_openWith.tif             -> IMG_0001_avif.avif\r\n"
      L"  plavif.exe --lossless photo.tif              -> photo_avif.avif\r\n"
      L"  plavif.exe -q 85 --effort 7 photo.tif        -> photo_avif.avif\r\n"
      L"  plavif.exe --subsampling 444 --depth 10 photo.tif\r\n"
      L"  plavif.exe -o D:\\Export *.tif                 -> D:\\Export\\<name>_avif.avif\r\n");
}

void PrintVersion(Output* out) {
  out->Raw(std::wstring(L"plavif ") + kVersionW + L" (libavif " +
           pl::Utf8ToWide(pl::LibavifVersionString()) + L"; " +
           pl::Utf8ToWide(pl::CodecVersionsString()) +
           L", Windows x64, WIC + libavif)\r\n");
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

bool ParseEncoder(const std::wstring& value, pl::AvifEncoderChoice* out) {
  std::wstring v = pl::ToLower(pl::Trim(value));
  if (v == L"auto") {
    *out = pl::AvifEncoderChoice::kAuto;
    return true;
  }
  if (v == L"svt" || v == L"svt-av1") {
    *out = pl::AvifEncoderChoice::kSvt;
    return true;
  }
  if (v == L"aom" || v == L"libaom") {
    *out = pl::AvifEncoderChoice::kAom;
    return true;
  }
  return false;
}

bool ParseSubsampling(const std::wstring& value, pl::AvifSubsampling* out) {
  std::wstring v = pl::ToLower(pl::Trim(value));
  if (v == L"auto") {
    *out = pl::AvifSubsampling::kAuto;
  } else if (v == L"420" || v == L"4:2:0") {
    *out = pl::AvifSubsampling::k420;
  } else if (v == L"422" || v == L"4:2:2") {
    *out = pl::AvifSubsampling::k422;
  } else if (v == L"444" || v == L"4:4:4") {
    *out = pl::AvifSubsampling::k444;
  } else if (v == L"400" || v == L"4:0:0") {
    *out = pl::AvifSubsampling::k400;
  } else {
    return false;
  }
  return true;
}

bool ParseDepth(const std::wstring& value, int* out) {
  std::wstring v = pl::ToLower(pl::Trim(value));
  if (v == L"auto") {
    *out = 0;
    return true;
  }
  if (v == L"8") {
    *out = 8;
    return true;
  }
  if (v == L"10") {
    *out = 10;
    return true;
  }
  if (v == L"12") {
    *out = 12;
    return true;
  }
  return false;
}

const wchar_t* EncoderName(pl::AvifEncoderChoice e) {
  switch (e) {
    case pl::AvifEncoderChoice::kSvt:
      return L"svt";
    case pl::AvifEncoderChoice::kAom:
      return L"aom";
    case pl::AvifEncoderChoice::kAuto:
    default:
      return L"auto";
  }
}

const wchar_t* SubsamplingName(pl::AvifSubsampling s) {
  switch (s) {
    case pl::AvifSubsampling::k420:
      return L"420";
    case pl::AvifSubsampling::k422:
      return L"422";
    case pl::AvifSubsampling::k444:
      return L"444";
    case pl::AvifSubsampling::k400:
      return L"400";
    case pl::AvifSubsampling::kAuto:
    default:
      return L"auto";
  }
}

bool LoadIni(const std::wstring& path, Config* cfg,
             std::vector<std::wstring>* warnings) {
  bool ok = false;
  std::wstring text = ReadTextFile(path, &ok);
  if (!ok) return false;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t eol = text.find_first_of(L"\r\n", pos);
    std::wstring line =
        text.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
    if (eol == std::wstring::npos) {
      pos = text.size() + 1;
    } else {
      wchar_t eol_ch = text[eol];
      pos = eol + 1;
      if (eol_ch == L'\r' && pos < text.size() && text[pos] == L'\n') ++pos;
    }
    line = pl::Trim(line);
    if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
    size_t eq = line.find(L'=');
    if (eq == std::wstring::npos) {
      warnings->push_back(L"ignoring malformed config line: " + line);
      continue;
    }
    std::wstring key = pl::ToLower(pl::Trim(line.substr(0, eq)));
    std::wstring value = pl::Trim(line.substr(eq + 1));
    bool b = false;
    int iv = 0;
    if (key == L"quality") {
      if (ParseIntRange(value, 0, 100, &iv)) {
        cfg->enc.quality = iv;
      } else {
        warnings->push_back(L"invalid quality value (expected 0..100): " + value);
      }
    } else if (key == L"lossless") {
      if (pl::ParseBool(value, &b)) cfg->enc.lossless = b;
      else warnings->push_back(L"invalid boolean value for lossless: " + value);
    } else if (key == L"effort") {
      if (ParseIntRange(value, 1, 10, &iv)) {
        cfg->enc.effort = iv;
      } else {
        warnings->push_back(L"invalid effort value (expected 1..10): " + value);
      }
    } else if (key == L"encoder") {
      pl::AvifEncoderChoice e = pl::AvifEncoderChoice::kAuto;
      if (ParseEncoder(value, &e)) {
        cfg->enc.encoder = e;
      } else {
        warnings->push_back(
            L"invalid encoder value (expected auto, svt or aom): " + value);
      }
    } else if (key == L"subsampling") {
      pl::AvifSubsampling s = pl::AvifSubsampling::k420;
      if (ParseSubsampling(value, &s)) {
        cfg->enc.subsampling = s;
      } else {
        warnings->push_back(
            L"invalid subsampling value (expected 420, 422, 444, 400 or "
            L"auto): " + value);
      }
    } else if (key == L"depth") {
      int d = 0;
      if (ParseDepth(value, &d)) {
        cfg->enc.depth = d;
      } else {
        warnings->push_back(
            L"invalid depth value (expected auto, 8, 10 or 12): " + value);
      }
    } else if (key == L"threads") {
      if (ParseIntRange(value, 0, 256, &iv)) {
        cfg->enc.threads = iv;
      } else {
        warnings->push_back(L"invalid threads value (expected 0..256): " + value);
      }
    } else if (key == L"keep_exif") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_exif = b;
      else warnings->push_back(L"invalid boolean value for keep_exif: " + value);
    } else if (key == L"keep_icc") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_icc = b;
      else warnings->push_back(L"invalid boolean value for keep_icc: " + value);
    } else if (key == L"keep_xmp") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_xmp = b;
      else warnings->push_back(L"invalid boolean value for keep_xmp: " + value);
    } else if (key == L"overwrite") {
      if (pl::ParseBool(value, &b)) cfg->overwrite = b;
      else warnings->push_back(L"invalid boolean value for overwrite: " + value);
    } else if (key == L"delete_temp") {
      if (pl::ParseBool(value, &b)) cfg->delete_temp = b;
      else warnings->push_back(L"invalid boolean value for delete_temp: " + value);
    } else if (key == L"log") {
      if (pl::ParseBool(value, &b)) cfg->log = b;
      else warnings->push_back(L"invalid boolean value for log: " + value);
    } else if (key == L"gui_errors") {
      if (pl::ParseBool(value, &b)) cfg->gui_errors = b;
      else warnings->push_back(L"invalid boolean value for gui_errors: " + value);
    } else if (key == L"progress") {
      if (pl::ParseBool(value, &b)) cfg->progress = b;
      else warnings->push_back(L"invalid boolean value for progress: " + value);
    } else if (key == L"jobs") {
      if (ParseIntRange(value, 0, 256, &iv)) cfg->jobs = iv;
      else warnings->push_back(L"invalid jobs value: " + value);
    } else if (key == L"suffix") {
      if (IsValidNameSuffix(value)) {
        cfg->suffix = value;
      } else {
        warnings->push_back(
            L"invalid suffix value (path separators or invalid filename "
            L"characters are not allowed): " + value);
      }
    } else if (key == L"temp_suffixes" || key == L"intermediate_suffixes") {
      std::vector<std::wstring> parsed = SplitSuffixList(value);
      if (parsed.empty()) {
        warnings->push_back(
            L"temp_suffixes is empty; keeping the defaults (_openWith, _DxO)");
      } else {
        cfg->temp_suffixes = std::move(parsed);
        NormalizeSuffixes(&cfg->temp_suffixes);
      }
    } else if (key == L"outdir" || key == L"output_dir") {
      if (value.empty()) {
        cfg->outdir.clear();
      } else {
        fs::path p(ExpandEnv(value));
        if (p.is_relative()) p = fs::path(ExeDir()) / p;
        cfg->outdir = p.lexically_normal().wstring();
      }
    } else {
      warnings->push_back(L"unknown config key: " + key);
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Processing
// ---------------------------------------------------------------------------

std::wstring ChooseOutputPath(const std::wstring& input, const Config& cfg) {
  return pl::ChooseOutputPath(input, cfg.outdir, cfg.suffix, L".avif",
                              L"_avif", cfg.temp_suffixes);
}

std::wstring DescribeQuality(const Config& cfg) {
  wchar_t buf[64];
  if (cfg.enc.lossless) return L"lossless";
  swprintf(buf, 64, L"quality %d", cfg.enc.quality);
  return buf;
}

std::wstring DescribeDepthSetting(const Config& cfg) {
  if (cfg.enc.depth == 0) return L"auto";
  return std::to_wstring(cfg.enc.depth) + L"-bit";
}

bool ProcessFile(IWICImagingFactory* factory, const std::wstring& input,
                 const Config& cfg, Output* out,
                 pl::OutputReservations* reserved,
                 std::mutex* write_mutex, std::wstring* error) {
  auto t0 = std::chrono::steady_clock::now();
  if (!FileExists(input)) {
    *error = L"file not found";
    return false;
  }
  std::error_code ec;
  uint64_t input_size = fs::file_size(input, ec);
  if (ec) input_size = 0;

  fs::path in_path(input);
  NameInfo ni = AnalyzeName(in_path.stem().wstring(), cfg.temp_suffixes);
  const std::wstring base = ChooseOutputPath(input, cfg);
  std::wstring output = base;

  pl::DecodedImage img;
  std::wstring derr;
  std::vector<std::string> meta_warnings;
  const pl::WicDecodeOptions decode_options;
  if (!pl::DecodeImageWithWic(factory, input, decode_options, &img, &derr,
                              &meta_warnings)) {
    *error = L"cannot decode image: " + derr;
    return false;
  }
  if (!img.iptc.empty()) {
    meta_warnings.push_back(
        "IPTC metadata is not supported in AVIF output; IPTC was skipped");
    img.iptc.clear();
  }
  pl::EncodeResult res;
  std::string eerr;
  if (!pl::EncodeAvif(img, cfg.enc, &res, &eerr, &meta_warnings)) {
    *error = L"libavif encoding failed: " + pl::Utf8ToWide(eerr);
    return false;
  }
  for (const auto& w : meta_warnings) {
    out->Info(L"note: " + in_path.filename().wstring() + L": " +
              pl::Utf8ToWide(w));
  }
  const std::vector<uint8_t>& encoded = res.data;
  const uint32_t width = img.width;
  const uint32_t height = img.height;
  const std::wstring& format = img.format;
  const bool icc_out = res.icc_embedded;
  const bool exif_out = res.exif_embedded;
  const bool xmp_out = res.xmp_embedded;

  std::wstring werr;
  std::wstring busy_note;
  WriteResult wr = WriteResult::kError;
  bool written = false;
  if (cfg.overwrite) {
    bool use_base = false;
    {
      std::lock_guard<std::mutex> lock(*write_mutex);
      if (!reserved->Contains(base)) {
        output = base;
        reserved->Add(output);
        use_base = true;
      }
    }
    if (use_base) {
      wr = WriteFileAtomic(output, encoded, true, &werr);
      if (wr == WriteResult::kOk) {
        written = true;
      } else if (wr != WriteResult::kBusy) {
        *error = L"cannot write " + output + L": " + werr;
        return false;
      }
    }
  }
  if (!written) {
    const bool was_busy = (wr == WriteResult::kBusy);
    bool attempted = false;
    for (int n = 0; n < 10000; ++n) {
      {
        std::lock_guard<std::mutex> lock(*write_mutex);
        output = (n == 0) ? base : InsertCounter(base, n);
        if (reserved->Contains(output)) continue;
        reserved->Add(output);
      }
      attempted = true;
      wr = WriteFileAtomic(output, encoded, false, &werr);
      if (wr == WriteResult::kOk) {
        written = true;
        if (was_busy) {
          busy_note = L"note: " + fs::path(base).filename().wstring() +
                      L" could not be replaced (in use or read-only); saved as " +
                      fs::path(output).filename().wstring();
        }
        break;
      }
      if (wr != WriteResult::kExists) break;
    }
    if (!written) {
      if (!attempted || wr == WriteResult::kExists) {
        *error = L"cannot find a unique output file name for " + base;
      } else {
        *error = L"cannot write " + output + L": " + werr;
      }
      return false;
    }
  }
  if (!busy_note.empty()) out->Info(busy_note);
  bool temp_deleted = false;
  std::wstring cleanup_note;
  if (ni.is_temp && cfg.delete_temp && !PathsEquivalent(input, output)) {
    if (DeleteFileW(input.c_str())) {
      temp_deleted = true;
    } else {
      cleanup_note = L" (could not remove intermediate file: error " +
                     std::to_wstring(GetLastError()) + L")";
    }
  }
  auto t1 = std::chrono::steady_clock::now();
  double secs = std::chrono::duration<double>(t1 - t0).count();
  double num_pixels = (double)width * (double)height;
  double bpp = num_pixels > 0 ? (double)encoded.size() * 8.0 / num_pixels : 0.0;

  if (!cfg.quiet) {
    std::wstring msg = in_path.filename().wstring() + L" -> " +
                       fs::path(output).filename().wstring() + L" | " +
                       std::to_wstring(width) + L"x" +
                       std::to_wstring(height) + L" " + format + L" | ";
    msg += DescribeQuality(cfg);
    const std::wstring enc_w = pl::Utf8ToWide(res.encoder);
    const std::wstring sub_w = pl::Utf8ToWide(res.subsampling);
    wchar_t ebuf[160];
    swprintf(ebuf, 160,
             L" | effort %d | encoder %ls | subsampling %ls | depth %d-bit",
             cfg.enc.effort, enc_w.c_str(), sub_w.c_str(), res.depth);
    msg += ebuf;
    msg += L" | " + HumanSize(input_size) + L" -> " +
           HumanSize(encoded.size()) + L" (";
    wchar_t tail[128];
    swprintf(tail, 128, L"%.3f bpp) | ICC ", bpp);
    msg += tail;
    msg += icc_out ? L"yes" : L"no";
    msg += L" | EXIF ";
    msg += exif_out ? L"yes" : L"no";
    msg += L" | XMP ";
    msg += xmp_out ? L"yes" : L"no";
    swprintf(tail, 128, L" | %.2fs", secs);
    msg += tail;
    if (temp_deleted) msg += L" | temp removed";
    msg += cleanup_note;
    out->Info(msg);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

struct CliOverrides {
  enum class Mode { kNone, kQuality, kLossless };
  Mode mode = Mode::kNone;  // last of -q / --lossless wins
  int quality = 80;
  bool has_effort = false;
  int effort = 5;
  bool has_encoder = false;
  pl::AvifEncoderChoice encoder = pl::AvifEncoderChoice::kAuto;
  bool has_subsampling = false;
  pl::AvifSubsampling subsampling = pl::AvifSubsampling::k420;
  bool has_depth = false;
  int depth = 0;
  bool has_threads = false;
  int threads = 0;
  bool no_exif = false;
  bool no_icc = false;
  bool no_xmp = false;
  bool has_outdir = false;
  std::wstring outdir;
  bool has_suffix = false;
  std::wstring suffix;
  std::vector<std::wstring> extra_temp_suffixes;
  bool has_overwrite = false;
  bool overwrite = true;
  bool has_delete_temp = false;
  bool delete_temp = true;
  bool quiet = false;
  bool verbose = false;
  bool no_gui = false;
  bool no_progress = false;
  bool has_jobs = false;
  int jobs = 1;
};

int Run(int argc, wchar_t** argv) {
  std::vector<std::wstring> inputs;
  std::vector<std::wstring> arg_errors;
  std::vector<std::wstring> warnings;
  CliOverrides ov;
  bool help = false, version = false;
  bool end_of_options = false;
  std::wstring config_override;

  auto need_value = [&](int* i, const std::wstring& opt, std::wstring* value) -> bool {
    if (*i + 1 >= argc) {
      arg_errors.push_back(L"missing value for " + opt);
      return false;
    }
    *value = argv[++(*i)];
    return true;
  };

  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    if (end_of_options || a.empty() || a[0] != L'-' || a == L"-") {
      inputs.push_back(a);
      continue;
    }
    if (a == L"--") {
      end_of_options = true;
      continue;
    }
    if (a == L"-h" || a == L"--help") {
      help = true;
      continue;
    }
    if (a == L"--version") {
      version = true;
      continue;
    }
    std::wstring value;
    if (a == L"-q" || a == L"--quality") {
      if (need_value(&i, a, &value)) {
        int q = 0;
        if (ParseIntRange(value, 0, 100, &q)) {
          ov.mode = CliOverrides::Mode::kQuality;
          ov.quality = q;
        } else {
          arg_errors.push_back(L"invalid quality (expected 0..100): " + value);
        }
      }
    } else if (a == L"--lossless") {
      ov.mode = CliOverrides::Mode::kLossless;
    } else if (a == L"-e" || a == L"--effort") {
      if (need_value(&i, a, &value)) {
        int e = 0;
        if (ParseIntRange(value, 1, 10, &e)) {
          ov.has_effort = true;
          ov.effort = e;
        } else {
          arg_errors.push_back(L"invalid effort (expected 1..10): " + value);
        }
      }
    } else if (a == L"--encoder") {
      if (need_value(&i, a, &value)) {
        pl::AvifEncoderChoice e = pl::AvifEncoderChoice::kAuto;
        if (ParseEncoder(value, &e)) {
          ov.has_encoder = true;
          ov.encoder = e;
        } else {
          arg_errors.push_back(
              L"invalid encoder (expected auto, svt or aom): " + value);
        }
      }
    } else if (a == L"--subsampling") {
      if (need_value(&i, a, &value)) {
        pl::AvifSubsampling s = pl::AvifSubsampling::k420;
        if (ParseSubsampling(value, &s)) {
          ov.has_subsampling = true;
          ov.subsampling = s;
        } else {
          arg_errors.push_back(
              L"invalid subsampling (expected 420, 422, 444, 400 or auto): " +
              value);
        }
      }
    } else if (a == L"--depth") {
      if (need_value(&i, a, &value)) {
        int d = 0;
        if (ParseDepth(value, &d)) {
          ov.has_depth = true;
          ov.depth = d;
        } else {
          arg_errors.push_back(
              L"invalid depth (expected auto, 8, 10 or 12): " + value);
        }
      }
    } else if (a == L"-j" || a == L"--threads") {
      if (need_value(&i, a, &value)) {
        int t = 0;
        if (ParseIntRange(value, 0, 256, &t)) {
          ov.has_threads = true;
          ov.threads = t;
        } else {
          arg_errors.push_back(L"invalid threads (expected 0..256): " + value);
        }
      }
    } else if (a == L"--no-exif") {
      ov.no_exif = true;
    } else if (a == L"--no-icc") {
      ov.no_icc = true;
    } else if (a == L"--no-xmp") {
      ov.no_xmp = true;
    } else if (a == L"-o" || a == L"--out") {
      if (need_value(&i, a, &value)) {
        std::wstring expanded = ExpandEnv(value);
        if (expanded.empty()) {
          arg_errors.push_back(L"empty output directory");
        } else {
          std::error_code ec;
          fs::path abs = fs::absolute(fs::path(expanded), ec);
          ov.has_outdir = true;
          ov.outdir = (ec ? fs::path(expanded) : abs).lexically_normal().wstring();
        }
      }
    } else if (a == L"--suffix") {
      if (need_value(&i, a, &value)) {
        if (!IsValidNameSuffix(value)) {
          arg_errors.push_back(
              L"invalid suffix (path separators or invalid filename "
              L"characters are not allowed): " + value);
        } else {
          ov.has_suffix = true;
          ov.suffix = value;
        }
      }
    } else if (a == L"--temp-suffix") {
      if (need_value(&i, a, &value)) {
        if (value.empty()) {
          arg_errors.push_back(L"empty value for --temp-suffix");
        } else {
          ov.extra_temp_suffixes.push_back(value);
        }
      }
    } else if (a == L"--overwrite") {
      ov.has_overwrite = true;
      ov.overwrite = true;
    } else if (a == L"--no-overwrite") {
      ov.has_overwrite = true;
      ov.overwrite = false;
    } else if (a == L"--delete-temp") {
      ov.has_delete_temp = true;
      ov.delete_temp = true;
    } else if (a == L"--keep-temp") {
      ov.has_delete_temp = true;
      ov.delete_temp = false;
    } else if (a == L"--config") {
      if (need_value(&i, a, &value)) config_override = value;
    } else if (a == L"--quiet") {
      ov.quiet = true;
    } else if (a == L"--verbose") {
      ov.verbose = true;
    } else if (a == L"--no-gui") {
      ov.no_gui = true;
    } else if (a == L"--no-progress") {
      ov.no_progress = true;
    } else if (a == L"--jobs") {
      if (need_value(&i, a, &value)) {
        int n = 0;
        if (ParseIntRange(value, 0, 256, &n)) {
          ov.has_jobs = true;
          ov.jobs = n;
        } else {
          arg_errors.push_back(L"invalid jobs value: " + value);
        }
      }
    } else {
      arg_errors.push_back(L"unknown option: " + a);
    }
  }

  Config cfg;
  std::wstring ini_path = config_override.empty()
                              ? (fs::path(ExeDir()) / L"plavif.ini").wstring()
                              : config_override;
  bool ini_loaded = LoadIni(ini_path, &cfg, &warnings);
  if (!ini_loaded && !config_override.empty()) {
    arg_errors.push_back(L"cannot read config file: " + ini_path);
  }

  // Apply CLI overrides on top of the ini / defaults.
  switch (ov.mode) {
    case CliOverrides::Mode::kQuality:
      cfg.enc.lossless = false;
      cfg.enc.quality = ov.quality;
      break;
    case CliOverrides::Mode::kLossless:
      cfg.enc.lossless = true;
      break;
    case CliOverrides::Mode::kNone:
      break;
  }
  if (ov.has_effort) cfg.enc.effort = ov.effort;
  if (ov.has_encoder) cfg.enc.encoder = ov.encoder;
  if (ov.has_subsampling) cfg.enc.subsampling = ov.subsampling;
  if (ov.has_depth) cfg.enc.depth = ov.depth;
  if (ov.has_threads) cfg.enc.threads = ov.threads;
  if (ov.no_exif) cfg.enc.keep_exif = false;
  if (ov.no_icc) cfg.enc.keep_icc = false;
  if (ov.no_xmp) cfg.enc.keep_xmp = false;
  if (ov.has_outdir) cfg.outdir = ov.outdir;
  if (ov.has_suffix) cfg.suffix = ov.suffix;
  for (const auto& s : ov.extra_temp_suffixes) {
    AddSuffixUnique(&cfg.temp_suffixes, s);
  }
  NormalizeSuffixes(&cfg.temp_suffixes);
  if (ov.has_overwrite) cfg.overwrite = ov.overwrite;
  if (ov.has_delete_temp) cfg.delete_temp = ov.delete_temp;
  if (ov.quiet) cfg.quiet = true;
  if (ov.verbose) cfg.verbose = true;
  if (ov.no_gui) cfg.gui_errors = false;
  if (ov.no_progress) cfg.progress = false;
  if (ov.has_jobs) cfg.jobs = ov.jobs;

  Output out;
  out.Init(kToolName, cfg.log);

  if (help) {
    PrintHelp(&out);
    out.Close();
    return 0;
  }
  if (version) {
    PrintVersion(&out);
    out.Close();
    return 0;
  }
  for (const auto& w : warnings) out.Info(L"config: " + w);

  if (!arg_errors.empty()) {
    for (const auto& e : arg_errors) out.Error(e);
    out.Raw(L"Use 'plavif.exe --help' for usage.\r\n");
    if (!out.has_console() && cfg.gui_errors) {
      std::wstring msg = arg_errors.front() +
                         L"\n\nUse 'plavif.exe --help' for usage.";
      MessageBoxW(nullptr, msg.c_str(), kToolName,
                  MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 2;
  }
  if (inputs.empty()) {
    out.Raw(L"plavif: no input files.\r\n");
    PrintHelp(&out);
    if (!out.has_console() && cfg.gui_errors) {
      MessageBoxW(nullptr,
                  L"No input files were given.\n\nAdd this executable in DxO PhotoLab via "
                  L"Image > Export to > Application, or run it from a terminal with "
                  L"image files as arguments.",
                  kToolName, MB_ICONINFORMATION | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 2;
  }

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr)) {
    out.Error(L"COM initialization failed");
    if (!out.has_console() && cfg.gui_errors) {
      pl::ShowMessageBox(kToolName, L"COM initialization failed.", true);
    }
    out.Close();
    return 1;
  }
  ComPtr<IWICImagingFactory> factory;
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    out.Error(L"Windows Imaging Component (WIC) is not available");
    if (!out.has_console() && cfg.gui_errors) {
      pl::ShowMessageBox(
          kToolName, L"Windows Imaging Component (WIC) is not available.",
          true);
    }
    CoUninitialize();
    out.Close();
    return 1;
  }

  const size_t effective_jobs =
      ResolveJobCount(cfg.jobs, inputs.size(), cfg.enc.threads);
  if (!cfg.quiet) {
    std::wstring header = std::wstring(L"plavif ") + kVersionW + L" | libavif " +
                          pl::Utf8ToWide(pl::LibavifVersionString()) +
                          L" (" + pl::Utf8ToWide(pl::CodecVersionsString()) +
                          L") | " + DescribeQuality(cfg);
    const std::wstring depth_setting = DescribeDepthSetting(cfg);
    wchar_t pbuf[192];
    swprintf(pbuf, 192,
             L" | effort %d | encoder %ls | subsampling %ls | depth %ls | threads ",
             cfg.enc.effort, EncoderName(cfg.enc.encoder),
             SubsamplingName(cfg.enc.subsampling), depth_setting.c_str());
    header += pbuf;
    if (cfg.enc.threads > 0) {
      header += std::to_wstring(cfg.enc.threads);
    } else {
      header += L"auto";
    }
    if (effective_jobs > 1) {
      swprintf(pbuf, 64, L" | jobs %zu", effective_jobs);
      header += pbuf;
    }
    header += L" | exif ";
    header += cfg.enc.keep_exif ? L"on" : L"off";
    header += L" | icc ";
    header += cfg.enc.keep_icc ? L"on" : L"off";
    header += L" | xmp ";
    header += cfg.enc.keep_xmp ? L"on" : L"off";
    if (!cfg.outdir.empty()) header += L" | outdir " + cfg.outdir;
    if (cfg.verbose) {
      header += L" | temp suffixes ";
      for (size_t i = 0; i < cfg.temp_suffixes.size(); ++i) {
        if (i) header += L", ";
        header += cfg.temp_suffixes[i];
      }
    }
    out.Info(header);
  }

  // Progress display:
  //  - console available: one-line bar for 2 or more inputs (see Output)
  //  - no console and stdout/stderr not redirected to pipes/files (e.g.
  //    launched from PhotoLab): small topmost window, also for a single
  //    input (animated bar). Redirected runs (pipes, files, CI) never
  //    create the window.
  const bool show_console_progress =
      cfg.progress && !cfg.quiet && out.has_console() && inputs.size() >= 2;
  const bool show_window_progress = cfg.progress && !cfg.quiet &&
                                    !out.is_console_attached() &&
                                    !out.has_redirected_stdio();
  pl::ProgressWindow progress_window;
  if (show_window_progress) {
    progress_window.Start(std::wstring(kToolName) + L" " + kVersionW,
                          inputs.size());
  }
  if (show_console_progress) out.BeginProgress((int)inputs.size());
  pl::OutputReservations reserved(inputs);
  std::vector<std::wstring> failures;
  int ok_count = 0;
  std::mutex write_mutex;
  if (effective_jobs <= 1) {
    for (size_t idx = 0; idx < inputs.size(); ++idx) {
      if (show_console_progress) out.UpdateProgress((int)idx);
      const auto& input = inputs[idx];
      std::wstring err;
      bool ok = false;
      try {
        ok = ProcessFile(factory.Get(), input, cfg, &out, &reserved,
                         &write_mutex, &err);
      } catch (const std::exception& e) {
        err = L"unexpected error: " + pl::Utf8ToWide(e.what());
      } catch (...) {
        err = L"unexpected error";
      }
      if (ok) {
        ++ok_count;
      } else {
        std::wstring msg = input + L": " + err;
        failures.push_back(msg);
        out.Error(msg);
      }
      if (show_window_progress) progress_window.Update(idx + 1);
    }
  } else {
    Config job_cfg = cfg;
    job_cfg.enc.threads = PerJobThreads(cfg.enc.threads, effective_jobs);
    std::atomic<size_t> next{0};
    std::atomic<int> ok_atomic{0};
    std::mutex failures_mutex;
    std::mutex progress_mutex;
    size_t progress_done = 0;
    auto report_done = [&]() {
      std::lock_guard<std::mutex> lock(progress_mutex);
      ++progress_done;
      if (show_console_progress) out.UpdateProgress((int)progress_done);
      if (show_window_progress) progress_window.Update(progress_done);
    };
    auto worker_fn = [&]() {
      const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      const bool co_ready = SUCCEEDED(co_hr);
      ComPtr<IWICImagingFactory> worker_factory;
      std::wstring setup_error;
      if (!co_ready) {
        setup_error = L"COM initialization failed";
      } else if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                         CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&worker_factory)))) {
        setup_error = L"Windows Imaging Component (WIC) is not available";
      }
      for (;;) {
        const size_t idx = next.fetch_add(1);
        if (idx >= inputs.size()) break;
        const auto& input = inputs[idx];
        std::wstring err = setup_error;
        bool ok = false;
        if (setup_error.empty()) {
          try {
            ok = ProcessFile(worker_factory.Get(), input, job_cfg, &out,
                             &reserved, &write_mutex, &err);
          } catch (const std::exception& e) {
            err = L"unexpected error: " + pl::Utf8ToWide(e.what());
          } catch (...) {
            err = L"unexpected error";
          }
        }
        if (ok) {
          ok_atomic.fetch_add(1);
        } else {
          std::wstring msg = input + L": " + err;
          {
            std::lock_guard<std::mutex> lock(failures_mutex);
            failures.push_back(msg);
          }
          out.Error(msg);
        }
        report_done();
      }
      if (co_ready) CoUninitialize();
    };
    std::vector<std::thread> workers;
    try {
      workers.reserve(effective_jobs);
      for (size_t i = 0; i < effective_jobs; ++i) {
        workers.emplace_back(worker_fn);
      }
    } catch (...) {
      // Keep going with whatever workers started; if none did, use this
      // thread so every input is still processed.
    }
    if (workers.empty()) worker_fn();
    for (auto& worker : workers) worker.join();
    ok_count = ok_atomic.load();
  }
  if (show_console_progress) out.EndProgress();
  if (show_window_progress) progress_window.Close();

  factory.Reset();
  CoUninitialize();

  if (!failures.empty()) {
    if (!out.has_console() && cfg.gui_errors) {
      std::wstring msg = L"plavif could not process " +
                         std::to_wstring(failures.size()) + L" file(s):\n\n";
      size_t shown = std::min<size_t>(failures.size(), 5);
      for (size_t i = 0; i < shown; ++i) msg += failures[i] + L"\n";
      if (failures.size() > shown) msg += L"...\n";
      MessageBoxW(nullptr, msg.c_str(), kToolName,
                  MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 1;
  }
  if (cfg.verbose && !cfg.quiet) {
    out.Info(L"done: " + std::to_wstring(ok_count) + L" file(s) encoded");
  }
  out.Close();
  return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  int rc = 1;
  if (argv) {
    try {
      rc = Run(argc, argv);
    } catch (...) {
      rc = 1;
    }
    LocalFree(argv);
  }
  return rc;
}
