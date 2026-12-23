"""Writes every sample that isn't a real EXR. They are committed, so this is
only needed to change them. It needs nothing but Python 3:

    python3 tests/make_samples.py

The result is always the same. make_exr.c writes the EXR files.
"""
import os
import struct
import sys

sys.dont_write_bytecode = True
from sample_tools import chunk, color, color16, color_float, grid, png, tiff

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'samples')


def write(name, data):
    with open(os.path.join(DIR, name), 'wb') as f:
        f.write(data)


# TGA. Stores BGR(A).

def tga(name, rows, kind, bits, desc, data):
    write(name, struct.pack('<BBBHHBHHHHBB', 0, 0, kind, 0, 0, 0, 0, 0,
                            len(rows[0]), len(rows), bits, desc) + data)


def bgr(rows):
    return bytes(v for row in rows for r, g, b, _ in row for v in (b, g, r))


def tga_rle(rows):
    out = bytearray()
    for row in rows:
        px = [bytes((b, g, r, a)) for r, g, b, a in row]
        n = 0
        while n < len(px):
            # Repeated pixels if there are at least 2, or else a raw packet
            # up to the next repetition.
            end = n + 1
            if px[n:n + 1] == px[n + 1:n + 2]:
                while end < len(px) and px[end] == px[n]:
                    end += 1
                out += bytes([127 + end - n]) + px[n]
            else:
                while end < len(px) and px[end:end + 1] != px[end + 1:end + 2]:
                    end += 1
                out += bytes([end - n - 1]) + b''.join(px[n:end])
            n = end
    return bytes(out)


TOP_DOWN = 0x20
rows = grid(13, 7)
tga('tga_rgb.tga', rows, 2, 24, TOP_DOWN, bgr(rows))
tga('tga_bottomup.tga', rows, 2, 24, 0, bgr(rows[::-1]))
rows = grid(13, 7, lambda x, y: color(max(x - y, 0), y))
tga('tga_rgba_rle.tga', rows, 10, 32, TOP_DOWN | 8, tga_rle(rows))
rows = grid(13, 7)
tga('tga_gray.tga', rows, 3, 8, TOP_DOWN,
    bytes(px[0] for row in rows for px in row))


# Radiance. Each row stores all R, then all G, B and exponents, with runs.

def hdr_rle(values):
    out = bytearray()
    n = 0
    while n < len(values):
        run = 1
        while n + run < len(values) and values[n + run] == values[n]:
            run += 1
        out += bytes([128 + run if run > 1 else 1, values[n]])
        n += run
    return bytes(out)


def rgbe(x, y):
    # Exponents from 123 to 135. 0 is black, whatever the other values are.
    exponent = 0 if (x, y) == (4, 2) else 123 + (x // 3 + y * 2) % 13
    return color(x // 2, y)[:3] + (exponent,)


rows = grid(11, 5, rgbe)
write('hdr_rgbe.hdr',
      b'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 5 +X 11\n' +
      b''.join(bytes([2, 2, 0, 11]) +
               b''.join(hdr_rle([px[c] for px in row]) for c in range(4))
               for row in rows))


# PNG.

write('wic_rgba8.png', png(
    7, 5, 8, 6,
    [bytes(v for px in row for v in px) for row in grid(7, 5)]))
write('wic_rgba16.png', png(
    7, 5, 16, 6,
    [b''.join(struct.pack('>4H', *px) for px in row)
     for row in grid(7, 5, color16)]))
write('wic_gray16.png', png(
    7, 5, 16, 0,
    [b''.join(struct.pack('>H', px[0]) for px in row)
     for row in grid(7, 5, color16)]))

# The first two of the five colors are transparent and half transparent.
palette = [color(n, n) for n in range(5)]
write('wic_palette.png', png(
    7, 5, 8, 3,
    [bytes((x + y * 3) % 5 for x in range(7)) for y in range(5)],
    chunk(b'PLTE', bytes(v for px in palette for v in px[:3])) +
    chunk(b'tRNS', bytes([0, 128]))))


# TIFF.

write('wic_float.tif', tiff(
    7, 5, 32, 3,
    b''.join(struct.pack('<3f', *px[:3])
             for row in grid(7, 5, color_float) for px in row)))
# 6: the first row is the right side. Shown as 5x7.
write('wic_orient6.tif', tiff(
    7, 5, 8, 1,
    bytes(v for row in grid(7, 5) for px in row for v in px[:3]), 6))


# Files that can't be opened.

TEXT = b'This is a text file, not an image.\n'
write('bad_empty.exr', b'')
for ext in ('exr', 'hdr', 'tga'):
    write('bad_text.' + ext, TEXT)
