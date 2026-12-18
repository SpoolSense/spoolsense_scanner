#!/usr/bin/env python3
"""Turn the PPM frames written by bambu_screen_preview into PNGs (#389).

    python3 bambu_screen_preview.py <dir> [--scale N]

Every <dir>/*.ppm becomes <dir>/*.png, scaled up N times (default 2) with
square pixels so the 240x240 screen is easy to inspect, and the PPM is removed.
Standard library only.
"""
import os
import struct
import sys
import zlib


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    fields = []
    pos = 0
    while len(fields) < 4:
        while pos < len(data) and data[pos:pos + 1].isspace():
            pos += 1
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        if pos >= len(data):
            raise ValueError(f"{path}: the header ends early")
        fields.append(data[start:pos])
    if fields[0] != b"P6" or fields[3] != b"255":
        raise ValueError(f"{path}: not an 8-bit P6 file")
    width, height = int(fields[1]), int(fields[2])
    if width <= 0 or height <= 0:
        raise ValueError(f"{path}: no pixels in a {width}x{height} frame")
    want = width * height * 3
    pixels = data[pos + 1:pos + 1 + want]
    if len(pixels) != want:
        raise ValueError(f"{path}: {len(pixels)} of {want} pixel bytes")
    return width, height, pixels


def png_chunk(kind, payload):
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def write_png(path, width, height, pixels, scale):
    rows = []
    stride = width * 3
    for y in range(height):
        row = pixels[y * stride:(y + 1) * stride]
        wide = b"".join(row[x * 3:x * 3 + 3] * scale for x in range(width))
        rows.extend([b"\x00" + wide] * scale)
    header = struct.pack(">IIBBBBB", width * scale, height * scale, 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(png_chunk(b"IHDR", header))
        f.write(png_chunk(b"IDAT", zlib.compress(b"".join(rows), 9)))
        f.write(png_chunk(b"IEND", b""))


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip())
        return 2
    folder = argv[1]
    scale = 2
    if "--scale" in argv:
        at = argv.index("--scale") + 1
        text = argv[at] if at < len(argv) else ""
        if not text.isdigit() or int(text) < 1:
            print(f"--scale needs a whole number of 1 or more, not {text!r}; nothing converted", file=sys.stderr)
            return 2
        scale = int(text)
    count = 0
    for name in sorted(os.listdir(folder)):
        if not name.endswith(".ppm"):
            continue
        src = os.path.join(folder, name)
        width, height, pixels = read_ppm(src)
        dst = os.path.join(folder, name[:-4] + ".png")
        write_png(dst, width, height, pixels, scale)
        os.remove(src)
        print(dst)
        count += 1
    if count == 0:
        print(f"no .ppm files in {folder}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
