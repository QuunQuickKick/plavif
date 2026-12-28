# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
"""Minimal ISOBMFF/AVIF inspector used by tests/run_tests.py.

This is not a full AVIF parser. It reads the boxes needed to verify what
plavif wrote: ftyp brands, item information (av01/Exif/mime), item locations,
item properties (ispe, pixi, colr, av1C, irot, imir) and the raw Exif/XMP item
payloads.
"""

import struct


def _u16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def _u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def _u64(b, o):
    return struct.unpack_from(">Q", b, o)[0]


def iter_boxes(data, start, end):
    """Yields (type, payload_start, box_end) for boxes in data[start:end]."""
    pos = start
    while pos + 8 <= end:
        size = _u32(data, pos)
        btype = data[pos + 4:pos + 8]
        header = 8
        if size == 1:
            if pos + 16 > end:
                break
            size = _u64(data, pos + 8)
            header = 16
        elif size == 0:
            size = end - pos
        if size < header or pos + size > end:
            break
        yield btype, pos + header, pos + size
        pos += size


def _parse_ftyp(data, start, end):
    major = data[start:start + 4].decode("latin1")
    minor = _u32(data, start + 4)
    brands = []
    p = start + 8
    while p + 4 <= end:
        brands.append(data[p:p + 4].decode("latin1"))
        p += 4
    return {"major": major, "minor": minor, "compatible": brands}


def _parse_infe(data, start, end):
    version = data[start]
    p = start + 4
    if version >= 3:
        item_id = _u32(data, p)
        p += 4
    else:
        item_id = _u16(data, p)
        p += 2
    p += 2  # item_protection_index
    item_type = data[p:p + 4].decode("latin1")
    p += 4
    rest = data[p:end]
    parts = rest.split(b"\x00")
    name = parts[0].decode("utf-8", "replace")
    content_type = ""
    if item_type == "mime" and len(parts) > 1:
        content_type = parts[1].decode("latin1")
    return item_id, {"type": item_type, "name": name,
                     "content_type": content_type}


def _parse_iinf(data, start, end):
    version = data[start]
    p = start + 4
    count = _u32(data, p) if version >= 1 else _u16(data, p)
    p += 4 if version >= 1 else 2
    items = {}
    for btype, ps, pe in iter_boxes(data, p, end):
        if btype == b"infe":
            item_id, info = _parse_infe(data, ps, pe)
            items[item_id] = info
    for info in items.values():
        info.setdefault("id", None)
    return items, count


def _read_uint(data, p, size):
    if size == 0:
        return 0, p
    if size == 4:
        return _u32(data, p), p + 4
    if size == 8:
        return _u64(data, p), p + 8
    if size == 2:
        return _u16(data, p), p + 2
    raise ValueError("unsupported iloc field size")


def _parse_iloc(data, start, end):
    version = data[start]
    p = start + 4
    sizes = data[p]
    offset_size = (sizes >> 4) & 0xF
    length_size = sizes & 0xF
    sizes2 = data[p + 1]
    base_offset_size = (sizes2 >> 4) & 0xF
    index_size = sizes2 & 0xF if version in (1, 2) else 0
    p += 2
    if version < 2:
        count = _u16(data, p)
        p += 2
    else:
        count = _u32(data, p)
        p += 4
    entries = {}
    for _ in range(count):
        if version < 2:
            item_id = _u16(data, p)
            p += 2
        else:
            item_id = _u32(data, p)
            p += 4
        construction = 0
        if version in (1, 2):
            construction = _u16(data, p) & 0xF
            p += 2
        p += 2  # data_reference_index
        base_offset, p = _read_uint(data, p, base_offset_size)
        extent_count = _u16(data, p)
        p += 2
        extents = []
        for _ in range(extent_count):
            if index_size:
                p += index_size
            offset, p = _read_uint(data, p, offset_size)
            length, p = _read_uint(data, p, length_size)
            extents.append((offset, length))
        entries[item_id] = {"construction": construction,
                            "base_offset": base_offset, "extents": extents}
    return entries


def _parse_ipco(data, start, end):
    props = []
    for btype, ps, pe in iter_boxes(data, start, end):
        t = btype.decode("latin1")
        prop = {"type": t}
        if t == "ispe":
            prop["width"] = _u32(data, ps + 4)
            prop["height"] = _u32(data, ps + 8)
        elif t == "pixi":
            n = data[ps + 4]
            prop["bits"] = list(data[ps + 5:ps + 5 + n])
        elif t == "colr":
            ctype = data[ps:ps + 4].decode("latin1")
            prop["colr_type"] = ctype
            if ctype == "nclx":
                prop["color_primaries"] = _u16(data, ps + 4)
                prop["transfer_characteristics"] = _u16(data, ps + 6)
                prop["matrix_coefficients"] = _u16(data, ps + 8)
                prop["full_range"] = bool(data[ps + 10] & 0x80)
            else:
                prop["icc"] = bytes(data[ps + 4:pe])
        elif t == "av1C":
            b1 = data[ps + 1]
            b2 = data[ps + 2]
            prop["profile"] = (b1 >> 5) & 0x7
            prop["level"] = b1 & 0x1F
            prop["high_bitdepth"] = bool(b2 & 0x40)
            prop["twelve_bit"] = bool(b2 & 0x20)
            prop["monochrome"] = bool(b2 & 0x10)
            prop["chroma_subsampling_x"] = bool(b2 & 0x08)
            prop["chroma_subsampling_y"] = bool(b2 & 0x04)
        elif t == "irot":
            prop["angle"] = data[ps] & 0x3
        elif t == "imir":
            prop["axis"] = data[ps] & 0x1
        props.append(prop)
    return props


def _parse_ipma(data, start, end):
    version = data[start]
    p = start + 4
    count = _u32(data, p)
    p += 4
    assoc = {}
    for _ in range(count):
        if version < 1:
            item_id = _u16(data, p)
            p += 2
        else:
            item_id = _u32(data, p)
            p += 4
        n = data[p]
        p += 1
        ids = []
        for _ in range(n):
            if version & 1:
                v = _u16(data, p)
                p += 2
            else:
                v = data[p]
                p += 1
            ids.append(v & (0x7FFF if version & 1 else 0x7F))
        assoc[item_id] = ids
    return assoc


def _parse_iprp(data, start, end):
    props = []
    assoc = {}
    for btype, ps, pe in iter_boxes(data, start, end):
        if btype == b"ipco":
            props = _parse_ipco(data, ps, pe)
        elif btype == b"ipma":
            assoc = _parse_ipma(data, ps, pe)
    return props, assoc


def _parse_meta(data, start, end):
    p = start + 4  # fullbox version/flags
    items = {}
    iloc = {}
    props = []
    assoc = {}
    for btype, ps, pe in iter_boxes(data, p, end):
        if btype == b"iinf":
            items, _ = _parse_iinf(data, ps, pe)
        elif btype == b"iloc":
            iloc = _parse_iloc(data, ps, pe)
        elif btype == b"iprp":
            props, assoc = _parse_iprp(data, ps, pe)
    return items, iloc, props, assoc


def parse_avif(path):
    with open(path, "rb") as f:
        data = f.read()
    out = {"path": path, "size": len(data), "ftyp": None, "items": {},
           "props": [], "associations": {}, "item_props": {}}
    meta = None
    for btype, ps, pe in iter_boxes(data, 0, len(data)):
        if btype == b"ftyp":
            out["ftyp"] = _parse_ftyp(data, ps, pe)
        elif btype == b"meta":
            meta = (ps, pe)
    if meta is None:
        raise ValueError("missing meta box")
    items, iloc, props, assoc = _parse_meta(data, meta[0], meta[1])
    out["items"] = items
    out["props"] = props
    out["associations"] = assoc
    primary = None
    for btype, ps, pe in iter_boxes(data, meta[0] + 4, meta[1]):
        if btype == b"pitm":
            version = data[ps]
            if version < 1:
                primary = _u16(data, ps + 4)
            else:
                primary = _u32(data, ps + 4)
    out["primary"] = primary
    for item_id, info in items.items():
        info["id"] = item_id
        names = []
        for idx in assoc.get(item_id, []):
            if 1 <= idx <= len(props):
                names.append(props[idx - 1]["type"])
        out["item_props"][item_id] = names

    def item_bytes(item_id):
        entry = iloc.get(item_id)
        if not entry or entry["construction"] != 0:
            return b""
        chunks = []
        for off, length in entry["extents"]:
            start = entry["base_offset"] + off
            chunks.append(bytes(data[start:start + length]))
        return b"".join(chunks)

    for item_id, info in items.items():
        if info["type"] == "Exif":
            info["payload"] = item_bytes(item_id)
        elif info["type"] == "mime" and info["content_type"] == "application/rdf+xml":
            info["payload"] = item_bytes(item_id)
    out["data"] = data
    return out


def primary_props(info, ptype):
    """Returns property dicts of `ptype` associated with the primary item."""
    ids = info["associations"].get(info["primary"], [])
    return [info["props"][i - 1] for i in ids
            if 1 <= i <= len(info["props"])
            and info["props"][i - 1]["type"] == ptype]


def find_item(info, item_type):
    for item_id, it in info["items"].items():
        if it["type"] == item_type and it["id"] == info["primary"]:
            return it
    for item_id, it in info["items"].items():
        if it["type"] == item_type:
            return it
    return None


def find_mime_item(info, content_type):
    for item_id, it in info["items"].items():
        if it["type"] == "mime" and it["content_type"] == content_type:
            return it
    return None
