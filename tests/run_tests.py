# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
"""End-to-end tests for plavif.exe (run with the project venv).

    .venv\\Scripts\\python.exe tests\\run_tests.py
"""
from __future__ import annotations

import ctypes
import io
import os
import shutil
import struct
import subprocess
import sys
import zlib

from PIL import Image, ImageCms
from PIL import features as pil_features
import numpy as np
import tifffile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import avif_check as ac
import make_testdata

XMP = make_testdata.synthetic_xmp()

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "tests", "data")
WORK = os.path.join(ROOT, "tests", "work")
EXE = os.path.join(ROOT, "build", "plavif", "plavif.exe")
INI = os.path.join(ROOT, "plavif", "plavif.ini")

passed = 0
failed = 0


def check(cond, msg):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print("FAIL:", msg)


def check_tiff_metadata(ex, label):
    """Checks tags that the direct TIFF EXIF extraction must preserve."""
    check(ex.get(271) == "TestMake", f"{label}: Make missing")
    ifd = ex.get_ifd(0x8769)

    def tag(t, default=None):
        v = ex.get(t)
        return ifd.get(t, default) if v is None else v

    check(tag(18246) == 0, f"{label}: RatingPercent not preserved")
    check(tag(18249) == 4, f"{label}: Rating not preserved")
    check(tag(65000) == make_testdata.RICH_UNKNOWN_TAG,
          f"{label}: unknown IFD0 tag not preserved")
    check(ifd.get(42036) == "Test Lens 50mm f/1.8",
          f"{label}: LensModel not preserved")
    check(ifd.get(37510) == make_testdata.RICH_USER_COMMENT,
          f"{label}: UserComment not preserved")
    check(ifd.get(37500) == make_testdata.RICH_MAKER_NOTE,
          f"{label}: MakerNote not preserved byte-for-byte")
    gps = ex.get_ifd(0x8825)
    check(gps.get(18) == "WGS-84", f"{label}: GPSMapDatum not preserved")


def run(args, cwd=None):
    p = subprocess.run(
        [EXE, "--no-gui"] + args,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=cwd or ROOT,
    )
    out = p.stdout.decode("utf-8", "replace")
    err = p.stderr.decode("utf-8", "replace")
    return p.returncode, out, err


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def write_bytes(path, data):
    with open(path, "wb") as f:
        f.write(data)


def work(name):
    return os.path.join(WORK, name)


def data(name):
    return os.path.join(DATA, name)


def props(info, ptype):
    return ac.primary_props(info, ptype)


def one_prop(info, ptype):
    found = props(info, ptype)
    return found[0] if found else None


def has_prop(info, ptype):
    return any(p["type"] == ptype for p in info["props"])


def icc_prop(info):
    for p in info["props"]:
        if p["type"] == "colr" and p["colr_type"] == "prof":
            return p["icc"]
    return b""


def nclx_prop(info):
    return next((p for p in props(info, "colr") if p["colr_type"] == "nclx"),
                None)


def decode_rgb(path):
    im = Image.open(path)
    im.load()
    return im


def rgb_array(im):
    return np.asarray(im.convert("RGB"), dtype=np.int16)


def mean_abs_diff(a, b):
    return float(np.abs(a.astype(np.int32) - b.astype(np.int32)).mean())


def make_png_chunk(tag, payload):
    return (struct.pack(">I", len(payload)) + tag + payload +
            struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))


def insert_png_chunk_before(path, tag, payload, before=b"IDAT"):
    b = read_bytes(path)
    pos = 8
    out = [b[:8]]
    done = False
    while pos < len(b):
        size = struct.unpack(">I", b[pos:pos + 4])[0]
        ctype = b[pos + 4:pos + 8]
        chunk = b[pos:pos + 12 + size]
        if not done and ctype == before:
            out.append(make_png_chunk(tag, payload))
            done = True
        out.append(chunk)
        pos += 12 + size
    write_bytes(path, b"".join(out))


def tiff_icc(path):
    with tifffile.TiffFile(path) as t:
        for tag in t.pages[0].tags.values():
            if tag.name == "InterColorProfile":
                return tag.value
    return b""


def main():
    if not pil_features.check("avif"):
        print("FAIL: Pillow in this environment does not support AVIF")
        sys.exit(1)
    if os.path.isdir(WORK):
        shutil.rmtree(WORK)
    os.makedirs(WORK)
    outdir = work("out")
    os.makedirs(outdir)

    # --- Version / help / argument errors ----------------------------------
    version = (read_bytes(os.path.join(ROOT, "VERSION")).decode().strip())
    rc, out, err = run(["--version"])
    check(rc == 0 and out.startswith(f"plavif {version} "),
          f"--version: rc={rc} out={out!r}")
    check("libavif 1.4.2" in out and "aom" in out and "svt" in out,
          f"--version should list libavif and codecs: {out!r}")
    rc, out, err = run(["--help"])
    check(rc == 0 and "plavif" in out and "--encoder" in out and
          "--subsampling" in out and "--depth" in out,
          f"--help: rc={rc}")
    check("--jpeg-transcode" not in out and "--distance" not in out,
          "--help should not mention removed pljxl options")
    rc, out, err = run([])
    check(rc == 2 and "no input files" in (out + err),
          f"no input: rc={rc} out={out!r} err={err!r}")
    rc, out, err = run(["--bogus"])
    check(rc == 2 and "unknown option" in err, f"unknown option: {rc} {err!r}")
    for bad_args, needle in [
        (["-q", "101"], "invalid quality"),
        (["-q", "-1"], "invalid quality"),
        (["-e", "0"], "invalid effort"),
        (["-j", "999"], "invalid threads"),
        (["--encoder", "rav1e"], "invalid encoder"),
        (["--subsampling", "411"], "invalid subsampling"),
        (["--depth", "9"], "invalid depth"),
        (["--suffix", "a/b"], "invalid suffix"),
    ]:
        rc, out, err = run(bad_args + ["dummy.png"])
        check(rc == 2 and needle in err,
              f"{bad_args}: rc={rc} err={err!r}")
    rc, out, err = run([work("does-not-exist.tif")])
    check(rc == 1 and "file not found" in err,
          f"missing input: rc={rc} err={err!r}")

    # --- Default 8-bit RGB TIFF --------------------------------------------
    src8 = Image.open(data("photo_srgb_8.png"))
    src8.load()
    src8_rgb = rgb_array(src8)
    src8_icc = src8.info.get("icc_profile", b"")
    rc, out, err = run(["-o", outdir, data("photo_srgb_8.tif")])
    p = os.path.join(outdir, "photo_srgb_8_avif.avif")
    check(rc == 0 and os.path.exists(p), f"default: rc={rc} err={err!r}")
    check(f"plavif {version} | libavif 1.4.2" in out and
          "quality 80 | effort 5 | encoder auto | subsampling 420 | depth auto | threads auto" in out and
          "exif on | icc on | xmp on" in out,
          f"default header: {out.splitlines()[0] if out else ''!r}")
    check("| quality 80 | effort 5 | encoder svt | subsampling 4:2:0 | depth 8-bit |" in out,
          f"default per-file log: {out!r}")
    check("ICC yes | EXIF yes | XMP yes" in out, f"default metadata log: {out!r}")
    info = ac.parse_avif(p)
    check(info["ftyp"]["major"] == "avif" and
          "avif" in info["ftyp"]["compatible"] and
          "mif1" in info["ftyp"]["compatible"],
          f"ftyp: {info['ftyp']}")
    check(info["primary"] == 1 and info["items"][1]["type"] == "av01",
          f"primary item: {info['items']}")
    ispe = one_prop(info, "ispe")
    check(ispe and ispe["width"] == 1800 and ispe["height"] == 1200,
          f"ispe: {ispe}")
    check(one_prop(info, "pixi")["bits"] == [8, 8, 8],
          f"pixi: {one_prop(info, 'pixi')}")
    av1c = one_prop(info, "av1C")
    check(av1c["high_bitdepth"] is False and av1c["monochrome"] is False and
          av1c["chroma_subsampling_x"] is True and
          av1c["chroma_subsampling_y"] is True and av1c["profile"] == 0,
          f"av1C: {av1c}")
    check(icc_prop(info) == src8_icc and len(icc_prop(info)) > 0,
          f"ICC should be embedded unchanged ({len(icc_prop(info))} vs {len(src8_icc)})")
    nx = nclx_prop(info)
    check(nx is not None and nx["color_primaries"] == 2 and
          nx["transfer_characteristics"] == 2 and
          nx["matrix_coefficients"] == 6 and nx["full_range"] is True,
          f"nclx with ICC: {nx}")
    exif_item = ac.find_item(info, "Exif")
    check(exif_item is not None and exif_item["payload"][:4] == b"\x00\x00\x00\x00",
          "Exif item should start with a zero TIFF header offset")
    check(exif_item and exif_item["payload"][4:8] in (b"II*\x00", b"MM\x00*"),
          "Exif item should contain a TIFF header")
    ex = Image.Exif()
    ex.load(b"Exif\x00\x00" + exif_item["payload"][4:])
    check_tiff_metadata(ex, "avif default")
    xmp_item = ac.find_mime_item(info, "application/rdf+xml")
    check(xmp_item is not None and xmp_item["payload"] == XMP,
          f"XMP item: {xmp_item and len(xmp_item['payload'])} vs {len(XMP)}")
    dec = decode_rgb(p)
    check(dec.format == "AVIF" and dec.size == (1800, 1200),
          f"Pillow decode: {dec.format} {dec.size}")
    check(dec.info.get("icc_profile") == src8_icc, "Pillow ICC mismatch")
    check(dec.info.get("xmp") == XMP, "Pillow XMP mismatch")
    check(len(dec.info.get("exif", b"")) > 0, "Pillow EXIF missing")
    diff = mean_abs_diff(rgb_array(dec), src8_rgb)
    check(diff < 6.0, f"default quality pixel diff too large: {diff}")
    check(os.path.getsize(p) < os.path.getsize(data("photo_srgb_8.tif")),
          "output should be smaller than the source TIFF")

    # --- Quality / effort / encoder / subsampling / depth -------------------
    rc, out, err = run(["-o", outdir, "-q", "100", "--suffix", "_q100",
                        data("photo_srgb_8.tif")])
    p_q100 = os.path.join(outdir, "photo_srgb_8_q100.avif")
    check(rc == 0 and "| quality 100 |" in out and "| lossless |" not in out,
          f"quality 100: rc={rc} out={out!r}")
    info = ac.parse_avif(p_q100)
    check("encoder svt" in out and "subsampling 4:2:0" in out and
          nclx_prop(info)["matrix_coefficients"] == 6,
          "quality 100 without --lossless must stay 4:2:0/BT.601 (not lossless)")
    dec = decode_rgb(p_q100)
    check(not np.array_equal(rgb_array(dec), src8_rgb),
          "quality 100 without --lossless should not be bit-exact")

    rc, out, err = run(["-o", outdir, "-q", "95", "-e", "9", "--encoder", "aom",
                        "--threads", "2", "--suffix", "_aom",
                        data("photo_srgb_8.png")])
    check(rc == 0 and "quality 95 | effort 9 | encoder aom | subsampling 4:2:0 | depth 8-bit" in out,
          f"aom options: rc={rc} out={out!r}")
    check("threads 2" in out, f"threads 2 not in header: {out!r}")

    rc, out, err = run(["-o", outdir, "--subsampling", "444", "--depth", "12",
                        "--encoder", "aom", "--suffix", "_444_12",
                        data("photo_srgb_8.png")])
    p444 = os.path.join(outdir, "photo_srgb_8_444_12.avif")
    check(rc == 0 and "subsampling 4:4:4 | depth 12-bit" in out,
          f"444/12: rc={rc} out={out!r}")
    info = ac.parse_avif(p444)
    av1c = one_prop(info, "av1C")
    check(one_prop(info, "pixi")["bits"] == [12, 12, 12] and
          av1c["high_bitdepth"] and av1c["twelve_bit"] and
          not av1c["chroma_subsampling_x"] and not av1c["chroma_subsampling_y"] and
          av1c["profile"] == 2,
          f"444/12 av1C/pixi: {av1c}")

    # SVT-AV1 does not encode 10-bit 4:2:2; auto must select libaom directly
    # without attempting SVT-AV1.
    rc, out, err = run(["-o", outdir, "--subsampling", "422", "--depth", "10",
                        "--suffix", "_422", data("photo_srgb_16.tif")])
    p422 = os.path.join(outdir, "photo_srgb_16_422.avif")
    check(rc == 0 and "retried with libaom" not in out and
          "encoder aom | subsampling 4:2:2 | depth 10-bit" in out,
          f"422/10 auto: rc={rc} out={out!r}")
    info = ac.parse_avif(p422)
    av1c = one_prop(info, "av1C")
    check(one_prop(info, "pixi")["bits"] == [10, 10, 10] and
          av1c["chroma_subsampling_x"] and not av1c["chroma_subsampling_y"] and
          not av1c["twelve_bit"],
          f"422 av1C: {av1c}")

    rc, out, err = run(["-o", outdir, "--subsampling", "400",
                        data("photo_srgb_8.png")])
    check(rc == 1 and "only valid for grayscale" in err,
          f"400 on color: rc={rc} err={err!r}")
    rc, out, err = run(["-o", outdir, "--encoder", "svt",
                        data("gray_8.png")])
    check(rc == 1 and "does not support grayscale" in err,
          f"svt gray: rc={rc} err={err!r}")
    rc, out, err = run(["-o", outdir, "--lossless", "--encoder", "svt",
                        "--suffix", "_svtll", data("photo_srgb_8.png")])
    check(rc == 1 and "libavif encoding failed" in err,
          f"svt lossless should fail cleanly: rc={rc} err={err!r}")

    # --- 16-bit input defaults to 10-bit -----------------------------------
    src16 = Image.open(data("photo_srgb_16.png"))
    src16.load()
    rc, out, err = run(["-o", outdir, "--suffix", "_16",
                        data("photo_srgb_16.tif")])
    p16 = os.path.join(outdir, "photo_srgb_16_16.avif")
    check(rc == 0 and "| encoder svt | subsampling 4:2:0 | depth 10-bit |" in out,
          f"16-bit default: rc={rc} out={out!r}")
    info = ac.parse_avif(p16)
    av1c = one_prop(info, "av1C")
    check(one_prop(info, "pixi")["bits"] == [10, 10, 10] and
          av1c["high_bitdepth"] and not av1c["twelve_bit"] and
          av1c["chroma_subsampling_x"] and av1c["chroma_subsampling_y"],
          f"16-bit av1C: {av1c}")
    dec = decode_rgb(p16)
    check(mean_abs_diff(rgb_array(dec), rgb_array(src16)) < 6.0,
          "16-bit default decode/pixel mismatch")
    rc, out, err = run(["-o", outdir, "--depth", "8", "--suffix", "_d8",
                        data("photo_srgb_16.tif")])
    p8 = os.path.join(outdir, "photo_srgb_16_d8.avif")
    check(rc == 0 and "depth 8-bit" in out and
          one_prop(ac.parse_avif(p8), "pixi")["bits"] == [8, 8, 8],
          f"--depth 8: rc={rc} out={out!r}")

    # --- Lossless -----------------------------------------------------------
    rc, out, err = run(["-o", outdir, "--lossless", "--subsampling", "420",
                        "--suffix", "_ll", data("photo_srgb_8.png")])
    p_ll = os.path.join(outdir, "photo_srgb_8_ll.avif")
    check(rc == 0 and "| lossless | effort 5 | encoder aom | subsampling 4:4:4 | depth 8-bit |" in out,
          f"lossless: rc={rc} out={out!r}")
    info = ac.parse_avif(p_ll)
    av1c = one_prop(info, "av1C")
    nx = nclx_prop(info)
    check(one_prop(info, "pixi")["bits"] == [8, 8, 8] and
          not av1c["chroma_subsampling_x"] and not av1c["chroma_subsampling_y"] and
          av1c["profile"] == 1 and
          nx["matrix_coefficients"] == 0 and nx["full_range"] is True,
          f"lossless props: {av1c} {nx}")
    check(icc_prop(info) == src8_icc, "lossless should keep ICC")
    dec = decode_rgb(p_ll)
    check(np.array_equal(rgb_array(dec), src8_rgb),
          "lossless 8-bit RGB must decode bit-exact via Pillow")

    rc, out, err = run(["-o", outdir, "--lossless", "--suffix", "_ll16",
                        data("photo_srgb_16.tif")])
    p_ll16 = os.path.join(outdir, "photo_srgb_16_ll16.avif")
    check(rc == 0 and
          "16-bit input is stored at 12-bit in AVIF; lossless is not bit-exact" in out and
          "| lossless | effort 5 | encoder aom | subsampling 4:4:4 | depth 12-bit |" in out,
          f"lossless 16-bit: rc={rc} out={out!r}")
    info = ac.parse_avif(p_ll16)
    av1c = one_prop(info, "av1C")
    check(one_prop(info, "pixi")["bits"] == [12, 12, 12] and
          av1c["twelve_bit"] and av1c["high_bitdepth"] and
          av1c["profile"] == 2 and nclx_prop(info)["matrix_coefficients"] == 0,
          f"lossless 16-bit props: {av1c}")
    decode_rgb(p_ll16)

    # --- Grayscale ----------------------------------------------------------
    gray8 = Image.open(data("gray_8.png"))
    gray8.load()
    rc, out, err = run(["-o", outdir, "--suffix", "_g8", data("gray_8.png")])
    pg8 = os.path.join(outdir, "gray_8_g8.avif")
    check(rc == 0 and "| encoder aom | subsampling 4:0:0 | depth 8-bit |" in out and
          "ICC no | EXIF no | XMP no" in out,
          f"gray 8: rc={rc} out={out!r}")
    info = ac.parse_avif(pg8)
    av1c = one_prop(info, "av1C")
    nx = nclx_prop(info)
    check(one_prop(info, "pixi")["bits"] == [8] and av1c["monochrome"] and
          nx["color_primaries"] == 1 and nx["transfer_characteristics"] == 13 and
          nx["matrix_coefficients"] == 6 and nx["full_range"],
          f"gray 8 props: {av1c} {nx}")
    dec = decode_rgb(pg8)
    check(dec.mode == "L" and dec.size == (1800, 1200),
          f"gray 8 Pillow mode: {dec.mode}")
    check(mean_abs_diff(np.asarray(dec.convert("L"), dtype=np.int16),
                        np.asarray(gray8.convert("L"), dtype=np.int16)) < 6.0,
          "gray 8 pixel diff too large")

    rc, out, err = run(["-o", outdir, "--lossless", "--suffix", "_g8ll",
                        data("gray_8.png")])
    pg8ll = os.path.join(outdir, "gray_8_g8ll.avif")
    check(rc == 0 and "| lossless | effort 5 | encoder aom | subsampling 4:0:0 | depth 8-bit |" in out,
          f"gray 8 lossless: rc={rc} out={out!r}")
    dec = decode_rgb(pg8ll)
    check(np.array_equal(np.asarray(dec.convert("L")),
                         np.asarray(gray8.convert("L"))),
          "gray 8 lossless must be bit-exact")

    gray16 = Image.open(data("gray_16.tif"))
    gray16.load()
    rc, out, err = run(["-o", outdir, "--suffix", "_g16", data("gray_16.tif")])
    pg16 = os.path.join(outdir, "gray_16_g16.avif")
    check(rc == 0 and "| encoder aom | subsampling 4:0:0 | depth 10-bit |" in out and
          "ICC no" in out,
          f"gray 16: rc={rc} out={out!r}")
    info = ac.parse_avif(pg16)
    check(one_prop(info, "pixi")["bits"] == [10] and
          one_prop(info, "av1C")["monochrome"] and
          nclx_prop(info) is not None,
          "gray 16 props")
    check(icc_prop(info) == b"", "RGB ICC must not be embedded in grayscale AVIF")
    dec = decode_rgb(pg16)
    src_gray8 = (np.asarray(gray16, dtype=np.uint16) >> 8).astype(np.int16)
    check(mean_abs_diff(np.asarray(dec.convert("L"), dtype=np.int16), src_gray8) < 6.0,
          "gray 16 pixel diff too large")

    rc, out, err = run(["-o", outdir, "--lossless", "--suffix", "_g16ll",
                        data("gray_16.tif")])
    pg16ll = os.path.join(outdir, "gray_16_g16ll.avif")
    check(rc == 0 and "not bit-exact" in out and "depth 12-bit" in out,
          f"gray 16 lossless: rc={rc} out={out!r}")
    check(one_prop(ac.parse_avif(pg16ll), "pixi")["bits"] == [12],
          "gray 16 lossless should be 12-bit")

    # --- Metadata controls --------------------------------------------------
    rc, out, err = run(["-o", outdir, "--no-icc", "--no-exif", "--no-xmp",
                        "--suffix", "_none", data("photo_srgb_8.png")])
    p_none = os.path.join(outdir, "photo_srgb_8_none.avif")
    check(rc == 0 and "ICC no | EXIF no | XMP no" in out,
          f"metadata off log: {out!r}")
    info = ac.parse_avif(p_none)
    check(sorted(v["type"] for v in info["items"].values()) == ["av01"],
          f"metadata off items: {info['items']}")
    check(icc_prop(info) == b"", "metadata off should have no ICC")
    nx = nclx_prop(info)
    check(nx["color_primaries"] == 1 and nx["transfer_characteristics"] == 13 and
          nx["matrix_coefficients"] == 6 and nx["full_range"],
          f"no-ICC should tag sRGB: {nx}")
    dec = decode_rgb(p_none)
    check("icc_profile" not in dec.info and dec.info.get("xmp") is None,
          "Pillow should not see removed metadata")

    wide_icc = tiff_icc(data("photo_widegamut_16.tif"))
    rc, out, err = run(["-o", outdir, "--suffix", "_wide",
                        data("photo_widegamut_16.tif")])
    p_wide = os.path.join(outdir, "photo_widegamut_16_wide.avif")
    check(rc == 0 and icc_prop(ac.parse_avif(p_wide)) == wide_icc and len(wide_icc) > 0,
          "wide-gamut ICC should be embedded unchanged")
    dec = decode_rgb(p_wide)
    desc = ImageCms.getProfileDescription(
        ImageCms.ImageCmsProfile(io.BytesIO(dec.info["icc_profile"]))).strip()
    check("Test Wide Gamut RGB" in desc, f"wide-gamut description: {desc!r}")

    # Orientation 6 -> irot angle 3, even when EXIF is not embedded.
    for label, extra in [("o6", []), ("o6noexif", ["--no-exif"])]:
        rc, out, err = run(["-o", outdir, "--suffix", "_" + label] + extra +
                           [data("photo_orient6_8.png")])
        p_o = os.path.join(outdir, "photo_orient6_8_" + label + ".avif")
        check(rc == 0 and os.path.exists(p_o), f"orient {label}: rc={rc} {err!r}")
        info = ac.parse_avif(p_o)
        irot = one_prop(info, "irot")
        check(irot is not None and irot["angle"] == 3,
              f"orient {label}: irot={irot}")
        if label == "o6":
            check(ac.find_item(info, "Exif") is not None and "EXIF yes" in out,
                  "orient o6 should keep EXIF")
        else:
            check(ac.find_item(info, "Exif") is None and "EXIF no" in out,
                  "orient o6noexif should drop EXIF but keep irot")
        decode_rgb(p_o)

    # All EXIF orientations map to the expected irot/imir properties.
    orient_expected = {
        2: {"imir": 1},
        3: {"irot": 2},
        4: {"imir": 0},
        5: {"irot": 1, "imir": 0},
        6: {"irot": 3},
        7: {"irot": 3, "imir": 0},
        8: {"irot": 1},
    }
    small_cols = (np.mgrid[0:48, 0:64][1] * 4 % 256).astype(np.uint8)
    small_rows = small_cols[:, ::-1]
    small_rgb = np.dstack([small_cols, small_rows, small_cols])
    for orient, want in orient_expected.items():
        ex = Image.Exif()
        ex[0x0112] = orient
        fn = work(f"orient_{orient}.png")
        Image.fromarray(small_rgb, "RGB").save(fn, exif=ex.tobytes())
        odir = work(f"orient_{orient}")
        os.makedirs(odir)
        rc, out, err = run(["--quiet", "--encoder", "aom", "--effort", "10",
                            "-o", odir, fn])
        op = os.path.join(odir, f"orient_{orient}_avif.avif")
        check(rc == 0 and os.path.exists(op),
              f"orient {orient}: rc={rc} err={err!r}")
        info = ac.parse_avif(op)
        got = {}
        irot = one_prop(info, "irot")
        imir = one_prop(info, "imir")
        if irot is not None:
            got["irot"] = irot["angle"]
        if imir is not None:
            got["imir"] = imir["axis"]
        check(got == want, f"orient {orient}: got {got}, want {want}")

    # Malformed EXIF payload in PNG is skipped, image still encodes.
    bad_png = work("bad_exif.png")
    small_rgb = src8_rgb[:96, :96].astype(np.uint8)
    Image.fromarray(small_rgb, "RGB").save(bad_png)
    insert_png_chunk_before(bad_png, b"eXIf", b"NOT_A_TIFF_HEADER")
    rc, out, err = run(["-o", outdir, "--suffix", "_badexif", bad_png])
    p_bad = os.path.join(outdir, "bad_exif_badexif.avif")
    check(rc == 0 and os.path.exists(p_bad) and "EXIF no" in out,
          f"malformed EXIF: rc={rc} out={out!r} err={err!r}")
    check(ac.find_item(ac.parse_avif(p_bad), "Exif") is None,
          "malformed EXIF should not produce an Exif item")

    # Oversized XMP (> 16 MiB) is skipped with a note.
    big_xmp = make_testdata.synthetic_xmp() + b" " * (17 << 20)
    big_tif = work("big_xmp.tif")
    tiny = np.zeros((32, 32, 3), dtype=np.uint8)
    tiny[..., 0] = 200
    tifffile.imwrite(big_tif, tiny, photometric="rgb",
                     extratags=[(700, "B", len(big_xmp), big_xmp, True)])
    rc, out, err = run(["-o", outdir, "--suffix", "_bigxmp", big_tif])
    p_big = os.path.join(outdir, "big_xmp_bigxmp.avif")
    check(rc == 0 and "XMP data is too large; XMP was skipped" in out and
          "XMP no" in out,
          f"oversized XMP: rc={rc} out={out!r} err={err!r}")
    check(ac.find_mime_item(ac.parse_avif(p_big), "application/rdf+xml") is None,
          "oversized XMP should not be embedded")

    # --- Input formats and alpha -------------------------------------------
    for src_name, suffix in [
        ("photo_srgb_8.png", "_png8"),
        ("photo_srgb_16.png", "_png16"),
        ("photo_srgb.jpg", "_jpg"),
        ("photo_srgb_16_lzw.tif", "_lzw"),
        ("photo_srgb_16_deflate.tif", "_deflate"),
        ("photo_srgb_16_packbits.tif", "_packbits"),
        ("photo_srgb_8.bmp", "_bmp"),
        ("photo_srgb_8.gif", "_gif"),
    ]:
        rc, out, err = run(["-o", outdir, "--suffix", suffix,
                            data(src_name)])
        stem = os.path.splitext(src_name)[0]
        ep = os.path.join(outdir, stem + suffix + ".avif")
        check(rc == 0 and os.path.exists(ep),
              f"{src_name}: rc={rc} err={err!r}")
    rc, out, err = run(["-o", outdir, "--suffix", "_rgbapng",
                        data("photo_rgba_8.png")])
    p_rgba = os.path.join(outdir, "photo_rgba_8_rgbapng.avif")
    check(rc == 0 and os.path.exists(p_rgba), f"RGBA: rc={rc} {err!r}")
    info = ac.parse_avif(p_rgba)
    check(sorted(v["type"] for v in info["items"].values()) == ["av01"] and
          one_prop(info, "pixi")["bits"] == [8, 8, 8],
          f"RGBA alpha should be dropped: {info['items']} {one_prop(info, 'pixi')}")
    dec = decode_rgb(p_rgba)
    check(dec.mode == "RGB", f"RGBA output should decode as RGB, got {dec.mode}")
    check(mean_abs_diff(rgb_array(dec), rgb_array(src8)) < 6.0,
          "RGBA output pixels differ from opaque RGB source")

    not_image = work("not_an_image.bin")
    write_bytes(not_image, b"this is not an image file at all")
    rc, out, err = run(["-o", outdir, not_image])
    check(rc == 1 and "cannot decode image" in err,
          f"invalid input: rc={rc} err={err!r}")

    # --- Output naming, temp files, overwrite -------------------------------
    naming = work("naming")
    os.makedirs(naming)
    dxo = os.path.join(naming, "NZ6_0001_DxO.tif")
    shutil.copyfile(data("photo_srgb_16_lzw.tif"), dxo)
    rc, out, err = run([dxo])
    check(rc == 0 and os.path.exists(os.path.join(naming, "NZ6_0001_avif.avif")),
          f"DxO naming: rc={rc} err={err!r} files={os.listdir(naming)}")
    check(not os.path.exists(dxo) and "temp removed" in out,
          f"DxO temp cleanup: out={out!r}")
    openwith = os.path.join(naming, "IMG_0001_openWith.tif")
    shutil.copyfile(data("photo_srgb_16_lzw.tif"), openwith)
    rc, out, err = run(["--keep-temp", openwith])
    check(rc == 0 and os.path.exists(openwith) and
          os.path.exists(os.path.join(naming, "IMG_0001_avif.avif")),
          f"openWith keep-temp: rc={rc} files={os.listdir(naming)}")
    rc, out, err = run(["--suffix", "", "-o", outdir, "--delete-temp",
                        data("photo_srgb_8.png")])
    check(rc == 0 and os.path.exists(os.path.join(outdir, "photo_srgb_8.avif")),
          f"empty suffix: rc={rc} err={err!r}")
    custom = os.path.join(naming, "custom_me.tif")
    shutil.copyfile(data("photo_srgb_16_lzw.tif"), custom)
    rc, out, err = run(["--temp-suffix", "_me", custom])
    check(rc == 0 and os.path.exists(os.path.join(naming, "custom_avif.avif")) and
          not os.path.exists(custom) and "temp removed" in out,
          f"custom temp suffix: rc={rc} files={os.listdir(naming)} out={out!r}")

    # Unicode paths, spaces and an uppercase extension.
    uni_dir = work("日本語 フォルダ")
    os.makedirs(uni_dir)
    uni_in = os.path.join(uni_dir, "写真 テスト_DxO.TIF")
    shutil.copyfile(data("photo_srgb_16_lzw.tif"), uni_in)
    rc, out, err = run(["--suffix", "", uni_in])
    uni_out = os.path.join(uni_dir, "写真 テスト.avif")
    check(rc == 0 and os.path.exists(uni_out) and not os.path.exists(uni_in),
          f"unicode path: rc={rc} err={err!r}")
    check(decode_rgb(uni_out).size == (1800, 1200),
          "unicode path output should decode")

    # Tiny and odd dimensions with auto tiling.
    odd_dir = work("odd")
    os.makedirs(odd_dir)
    for w_, h_ in [(1, 1), (17, 13)]:
        arr = (np.arange(w_ * h_ * 3, dtype=np.uint32).reshape(h_, w_, 3) *
               37 % 256).astype(np.uint8)
        opng = os.path.join(odd_dir, f"odd_{w_}x{h_}.png")
        Image.fromarray(arr, "RGB").save(opng)
        rc, out, err = run(["--quiet", "-o", odd_dir, opng])
        odd_out = os.path.join(odd_dir, f"odd_{w_}x{h_}_avif.avif")
        check(rc == 0 and os.path.exists(odd_out),
              f"odd size {w_}x{h_}: rc={rc} err={err!r}")

    # no-overwrite picks -1, -2, ...
    now = work("nooverwrite")
    os.makedirs(now)
    for _ in range(3):
        rc, out, err = run(["-o", now, "--no-overwrite", data("photo_srgb_8.png")])
        check(rc == 0, f"no-overwrite run: rc={rc} err={err!r}")
    names = sorted(os.listdir(now))
    check(names == ["photo_srgb_8_avif-1.avif", "photo_srgb_8_avif-2.avif",
                    "photo_srgb_8_avif.avif"], f"no-overwrite names: {names}")

    # Default overwrite replaces the output.
    ow = work("overwrite")
    os.makedirs(ow)
    rc1, _, err1 = run(["-o", ow, data("photo_srgb_8.png")])
    rc2, _, err2 = run(["-o", ow, data("photo_srgb_8.png")])
    check(rc1 == 0 and rc2 == 0 and os.listdir(ow) == ["photo_srgb_8_avif.avif"],
          f"overwrite: rc={rc1},{rc2} files={os.listdir(ow)} {err1} {err2}")

    # Locked existing output -> fallback to -1.avif, original untouched.
    lock_dir = work("locked")
    os.makedirs(lock_dir)
    rc, _, err = run(["-o", lock_dir, "--suffix", "_lk", data("photo_srgb_8.png")])
    locked_out = os.path.join(lock_dir, "photo_srgb_8_lk.avif")
    check(rc == 0 and os.path.exists(locked_out), f"locked setup: rc={rc} {err!r}")
    original = read_bytes(locked_out)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateFileW.restype = ctypes.c_void_p
    handle = kernel32.CreateFileW(locked_out, 0x80000000, 0x1, None, 3, 0, None)
    check(handle not in (None, ctypes.c_void_p(-1).value), "could not lock output")
    try:
        rc, out, err = run(["-o", lock_dir, "--suffix", "_lk",
                            data("photo_srgb_8.png")])
        check(rc == 0 and os.path.exists(os.path.join(lock_dir, "photo_srgb_8_lk-1.avif")),
              f"locked overwrite: rc={rc} files={os.listdir(lock_dir)} err={err!r}")
        check("could not be replaced" in out, f"locked note missing: {out!r}")
        check(read_bytes(locked_out) == original, "locked original must be untouched")
        rc, out, err = run(["-o", lock_dir, "--suffix", "_lk",
                            data("photo_srgb_8.png")])
        check(rc == 0 and os.path.exists(os.path.join(lock_dir, "photo_srgb_8_lk-2.avif")),
              f"second locked overwrite: rc={rc} files={os.listdir(lock_dir)}")
    finally:
        kernel32.CloseHandle(ctypes.c_void_p(handle))

    # Read-only existing output -> fallback.
    ro_dir = work("readonly")
    os.makedirs(ro_dir)
    rc, _, err = run(["-o", ro_dir, "--suffix", "_ro", data("photo_srgb_8.png")])
    ro_out = os.path.join(ro_dir, "photo_srgb_8_ro.avif")
    check(rc == 0 and os.path.exists(ro_out), f"readonly setup: rc={rc} {err!r}")
    os.chmod(ro_out, 0o444)
    try:
        rc, out, err = run(["-o", ro_dir, "--suffix", "_ro", data("photo_srgb_8.png")])
        check(rc == 0 and os.path.exists(os.path.join(ro_dir, "photo_srgb_8_ro-1.avif")),
              f"readonly overwrite: rc={rc} files={os.listdir(ro_dir)} err={err!r}")
    finally:
        os.chmod(ro_out, 0o666)

    # --- INI configuration --------------------------------------------------
    cfg_path = work("test.ini")
    with open(cfg_path, "w", encoding="utf-8") as f:
        f.write(
            "# test config\n"
            "quality=55\n"
            "effort=3\n"
            "encoder=aom\n"
            "subsampling=444\n"
            "depth=8\n"
            "keep_exif=false\n"
            "keep_icc=false\n"
            "keep_xmp=false\n"
            "suffix=_cfg\n"
            "overwrite=false\n"
        )
    cfg_out = work("cfgout")
    os.makedirs(cfg_out)
    rc, out, err = run(["--config", cfg_path, "-o", cfg_out,
                        data("photo_srgb_8.png")])
    p_cfg = os.path.join(cfg_out, "photo_srgb_8_cfg.avif")
    check(rc == 0 and os.path.exists(p_cfg), f"ini: rc={rc} err={err!r}")
    check("quality 55 | effort 3 | encoder aom | subsampling 4:4:4 | depth 8-bit" in out,
          f"ini options not applied: {out!r}")
    check("exif off | icc off | xmp off" in out, f"ini metadata flags: {out!r}")
    info = ac.parse_avif(p_cfg)
    check(sorted(v["type"] for v in info["items"].values()) == ["av01"] and
          icc_prop(info) == b"" and nclx_prop(info)["color_primaries"] == 1,
          "ini config should drop all metadata and tag sRGB")
    rc, out, err = run(["--config", cfg_path, "-o", cfg_out,
                        "-q", "70", "--encoder", "svt", "--subsampling", "420",
                        "--depth", "10", data("photo_srgb_8.png")])
    check(rc == 0 and "quality 70 | effort 3 | encoder svt | subsampling 4:2:0 | depth 10-bit" in out,
          f"CLI should override ini: rc={rc} out={out!r}")
    rc, out, err = run(["--config", cfg_path, "-o", cfg_out, "--lossless",
                        "-q", "40", data("photo_srgb_8.png")])
    check(rc == 0 and "| quality 40 |" in out and "| lossless |" not in out,
          f"last of --lossless/-q should win (quality): rc={rc} out={out!r}")
    rc, out, err = run(["--config", cfg_path, "-o", cfg_out, "-q", "40",
                        "--lossless", data("photo_srgb_8.png")])
    check(rc == 0 and "| lossless |" in out,
          f"last of -q/--lossless should win (lossless): rc={rc} out={out!r}")

    bad_cfg = work("bad.ini")
    with open(bad_cfg, "w", encoding="utf-8") as f:
        f.write("effort=99\nencoder=nope\nunknown_key=1\nbroken line\n")
    rc, out, err = run(["--config", bad_cfg, "-o", cfg_out,
                        data("photo_srgb_8.png")])
    check(rc == 0 and "config: invalid effort" in out and
          "config: invalid encoder" in out and
          "config: unknown config key: unknown_key" in out and
          "config: ignoring malformed config line" in out,
          f"invalid ini values: rc={rc} out={out!r}")
    rc, out, err = run(["--config", work("missing.ini"), data("photo_srgb_8.png")])
    check(rc == 2 and "cannot read config file" in err,
          f"missing config: rc={rc} err={err!r}")
    check(os.path.exists(INI), "plavif.ini missing from repository")
    ini_text = read_bytes(INI).decode("utf-8")
    check("quality=80" in ini_text and "effort=5" in ini_text and
          "subsampling=420" in ini_text and "encoder=auto" in ini_text and
          "suffix=_avif" in ini_text,
          "plavif.ini defaults")

    # --- Multiple inputs, quiet, verbose ------------------------------------
    multi = work("multi")
    os.makedirs(multi)
    rc, out, err = run(["--quiet", "-o", multi, data("photo_srgb_8.png"),
                        data("gray_8.png")])
    check(rc == 0 and out == "" and
          sorted(os.listdir(multi)) == ["gray_8_avif.avif",
                                        "photo_srgb_8_avif.avif"],
          f"quiet multi: rc={rc} out={out!r} files={os.listdir(multi)}")
    # Multiple inputs processed in parallel. Use one encoder thread per file
    # so sequential and parallel outputs can be compared byte-for-byte.
    par_seq = work("multi_par_seq")
    par = work("multi_parallel")
    os.makedirs(par_seq)
    os.makedirs(par)
    par_inputs = [data("photo_srgb_8.png"), data("gray_8.png")]
    rc, _, err = run(["--jobs", "1", "--threads", "1", "-o", par_seq] + par_inputs)
    check(rc == 0, f"parallel baseline exit {rc} {err}")
    rc, out, err = run(["--jobs", "4", "--threads", "1", "-o", par] + par_inputs)
    check(rc == 0 and sorted(os.listdir(par)) == [
        "gray_8_avif.avif", "photo_srgb_8_avif.avif"
    ], f"parallel multi: rc={rc} err={err!r} files={os.listdir(par)}")
    for name in ("gray_8_avif.avif", "photo_srgb_8_avif.avif"):
        check(read_bytes(os.path.join(par, name)) ==
              read_bytes(os.path.join(par_seq, name)),
              f"parallel output differs from sequential: {name}")

    # Parallel jobs must still allocate unique names for colliding outputs.
    dupdir = work("multi_parallel_dup")
    os.makedirs(dupdir)
    dup_png = os.path.join(dupdir, "same_stem.png")
    dup_tif = os.path.join(dupdir, "same_stem.tif")
    shutil.copyfile(data("photo_srgb_8.png"), dup_png)
    shutil.copyfile(data("photo_srgb_8.tif"), dup_tif)
    dupe_out = work("multi_parallel_dup_out")
    os.makedirs(dupe_out)
    rc, _, err = run(["--jobs", "4", "--threads", "1", "-o", dupe_out,
                      "--suffix", "", dup_png, dup_tif])
    check(rc == 0 and sorted(os.listdir(dupe_out)) == [
        "same_stem-1.avif", "same_stem.avif"
    ], f"parallel duplicate-name: rc={rc} err={err!r} files={os.listdir(dupe_out)}")

    rc, out, err = run(["-o", multi, "--verbose", data("photo_srgb_8.png"),
                        work("missing-one.tif")])
    check(rc == 1 and "file not found" in err and
          "photo_srgb_8.png -> photo_srgb_8_avif.avif" in out,
          f"multi with failure: rc={rc} out={out!r} err={err!r}")
    rc, out, err = run(["-o", multi, "--verbose", "--suffix", "_v",
                        data("photo_srgb_8.png")])
    check(rc == 0 and "done: 1 file(s) encoded" in out,
          f"verbose done line: rc={rc} out={out!r}")
    rc, out, err = run(["-o", multi, "--no-progress", "--quiet",
                        data("photo_srgb_8.png")])
    check(rc == 0, f"--no-progress: rc={rc} err={err!r}")

    print(f"\n{passed} passed, {failed} failed")
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
