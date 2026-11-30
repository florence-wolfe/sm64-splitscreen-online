#!/usr/bin/env python3
"""Makes the intro's subtitle read "Online Multiplayer" instead of Kaze's "Splitscreen Multiplayer":
prints a C file with the new texture, made at build time from the base ROM's own, and a fingerprint of
the original, for src/title.c.

The subtitle is a 128x16 RGBA16 texture at 0xB4A0 in the intro's segment 7 (MIO0 at ROM 0x269670): light
letters on an opaque, almost black background. "Multiplayer" stays as it is; "nline" is cut from
"Splitscreen" column by column (background included, so it joins up); the O, which the subtitle lacks, is
drawn as a ring as tall as the S, coloured row by row like the l's stroke.

usage: tools/subtitle.py BASEROM > subtitle.c
"""
import math
import struct
import sys

INTRO_SEGMENT_7 = 0x269670
SUBTITLE = 0xB4A0
W, H = 128, 16
# Columns of the original: "Multiplayer", and letters of "Splitscreen".
MULTIPLAYER = range(64, 125)
LETTER_L, LETTER_I, LETTER_E, LETTER_N = range(16, 19), range(19, 21), range(41, 47), range(55, 62)
STROKE = 17  # the l's full-height stroke
FINGERPRINT_AT = 7 * W + 8  # a stretch of the S's and p's strokes


def mio0(data, at):
    if data[at:at + 4] != b"MIO0":
        sys.exit(f"no MIO0 block at ROM {at:#x}: not Kaze's ROM?")
    size, comp, raw = struct.unpack(">III", data[at + 4:at + 16])
    out = bytearray()
    bits_at, comp_at, raw_at, bit = at + 16, at + comp, at + raw, 0
    while len(out) < size:
        if bit == 0:
            layout = struct.unpack(">I", data[bits_at:bits_at + 4])[0]
            bits_at, bit = bits_at + 4, 32
        bit -= 1
        if layout >> bit & 1:
            out.append(data[raw_at])
            raw_at += 1
        else:
            v = struct.unpack(">H", data[comp_at:comp_at + 2])[0]
            comp_at += 2
            for _ in range((v >> 12) + 3):
                out.append(out[-((v & 0xFFF) + 1)])
    return bytes(out)


def main():
    rom = open(sys.argv[1], "rb").read()
    segment = mio0(rom, INTRO_SEGMENT_7)
    px = struct.unpack(f">{W * H}H", segment[SUBTITLE:SUBTITLE + W * H * 2])
    column = lambda x: [px[y * W + x] for y in range(H)]
    rgb = lambda v: (v >> 11 & 31, v >> 6 & 31, v >> 1 & 31)
    background, stroke = column(W - 1), column(STROKE)

    def o_glyph(width=10, top=1.2, bottom=10.8, thickness=1.5):
        """An elliptical ring, 4x4 supersampled, blended from the background to the stroke colour."""
        cx, cy, rx, ry = (width - 1) / 2, (top + bottom) / 2, (width - 1) / 2, (bottom - top) / 2
        inner = 1 - thickness / min(rx, ry)
        columns = []
        for x in range(width):
            out = []
            for y in range(H):
                hits = sum(
                    inner <= math.hypot((x - 0.375 + sx / 4 - cx) / rx, (y - 0.375 + sy / 4 - cy) / ry) <= 1
                    for sx in range(4) for sy in range(4)
                )
                b, s = rgb(background[y]), rgb(stroke[y])
                r, g, bl = (round(bb + (ss - bb) * hits / 16) for bb, ss in zip(b, s))
                out.append(r << 11 | g << 6 | bl << 1 | 1)
            columns.append(out)
        return columns

    def letters(*ranges):
        return [column(x) for r in ranges for x in r]

    text = o_glyph() + letters(LETTER_N, LETTER_L, LETTER_I) + [background] + letters(LETTER_N, LETTER_E)
    text += [background] * 3 + letters(MULTIPLAYER)
    left = (W - len(text)) // 2
    columns = [background] * left + text + [background] * (W - left - len(text))
    texture = [columns[x][y] for y in range(H) for x in range(W)]
    fingerprint = struct.unpack(">4I", struct.pack(">8H", *px[FINGERPRINT_AT:FINGERPRINT_AT + 8]))

    print("/* Made by tools/subtitle.py from the base ROM: the intro's subtitle as \"Online Multiplayer\". */")
    print('#include "title.h"')
    print(f"const u32 subtitle_offset = {SUBTITLE:#x};")
    print(f"const u32 subtitle_fingerprint_at = {FINGERPRINT_AT * 2:#x};")
    print("const u32 subtitle_fingerprint[4] = { " + ", ".join(f"{w:#010x}" for w in fingerprint) + " };")
    words = struct.unpack(f">{W * H // 2}I", struct.pack(f">{W * H}H", *texture))
    print(f"const u32 subtitle_texture[{len(words)}] = {{")
    for i in range(0, len(words), 8):
        print("    " + ", ".join(f"{w:#010x}" for w in words[i:i + 8]) + ",")
    print("};")


if __name__ == "__main__":
    main()
