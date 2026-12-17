"""Synthetic font fixture generators from Bunker (MIT), for local QA only."""
import io
import struct
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen
import game_fonts

def cff_font(chars: dict[str, int], upem: int = 1000, name: str = "Test") -> bytes:
    """A CFF (OTTO) font: one square per character, with the given advance widths."""
    order = [".notdef"] + [f"uni{ord(c):04X}" for c in chars]
    builder = FontBuilder(upem, isTTF=False)
    builder.setupGlyphOrder(order)
    builder.setupCharacterMap({ord(c): f"uni{ord(c):04X}" for c in chars})
    strings, metrics = {}, {}
    for glyph, width in [(".notdef", upem // 2)] + [(f"uni{ord(c):04X}", w) for c, w in chars.items()]:
        pen = T2CharStringPen(width, None)
        pen.moveTo((10, 0)); pen.lineTo((10, upem // 2)); pen.lineTo((width - 10, upem // 2)); pen.lineTo((width - 10, 0))
        pen.closePath()
        strings[glyph] = pen.getCharString()
        metrics[glyph] = (width, 10)
    builder.setupCFF(name, {"FullName": name}, strings, {})
    builder.setupHorizontalMetrics(metrics)
    builder.setupHorizontalHeader(ascent=upem * 4 // 5, descent=-upem // 5)
    builder.setupNameTable({"familyName": name, "styleName": "Regular"})
    builder.setupOS2()
    builder.setupPost()
    out = io.BytesIO()
    builder.save(out)
    return out.getvalue()

def _align(data: bytearray, n: int):
    data += b"\0" * ((-len(data)) % n)

def unity_file(objects: list[tuple[int, int, bytes]], version: int = 21, big_endian: bool = False) -> bytes:
    """A serialized file (format 21, no type tree) holding objects (path id, class id, body)."""
    classes = sorted({cls for _, cls, _ in objects})
    meta = bytearray(b"2019.4.9f1\0" + struct.pack("<i", 13) + b"\0")
    meta += struct.pack("<i", len(classes))
    for cls in classes:
        meta += struct.pack("<ibh", cls, 0, -1) + (b"\0" * 16 if cls == 114 else b"") + b"\0" * 16
    meta += struct.pack("<i", len(objects))
    entries, body, start = [], bytearray(), 0
    for path_id, cls, data in objects:
        _align(body, 8)
        entries.append((path_id, len(body), len(data), classes.index(cls)))
        body += data
    for path_id, offset, size, index in entries:
        while (20 + len(meta)) % 4:
            meta += b"\0"
        meta += struct.pack("<qIIi", path_id, offset, size, index)
    meta += struct.pack("<iii", 0, 0, 0) + b"\0"
    data_offset = 20 + len(meta)
    data_offset += (-data_offset) % 16
    header = struct.pack(">IIII", len(meta), data_offset + len(body), version, data_offset) + bytes([int(big_endian), 0, 0, 0])
    out = bytearray(header + meta)
    _align(out, 16)
    return bytes(out + body)

def font_object(name: str, font: bytes, tail: bytes = b"\x01\x02\x03\x04") -> bytes:
    """A Font object's body: m_Name, some fields, m_FontData, more fields."""
    encoded = name.encode()
    body = bytearray(struct.pack("<i", len(encoded)) + encoded)
    _align(body, 4)
    body += struct.pack("<fii", 1.5, 0, 7)
    body += struct.pack("<i", len(font)) + font
    _align(body, 4)
    return bytes(body + tail)

def game_font_files() -> dict[str, bytes]:
    """The three Android font files, each a Unity file with one small CFF font of the right name."""
    return {path: unity_file([(3, 128, font_object(g.name, cff_font({"A": 600, "\u0416": 1000}, name=f"F{i}")))])
            for i, (path, g) in enumerate(zip(game_fonts.ANDROID_FONT_FILES, game_fonts.GAME_FONTS))}

