"""Writes the samples here, and expected.txt with what tests/dump.c has to
print for them. They are committed, so this is only needed to change them. It
needs nothing but Python 3:

    python3 mac/tests/make_samples.py

The result is always the same. The expected values come from the pixels below,
never from the code under test. For cmyk.tif and lab.tif there are none,
because every system converts them in its own way.

flat.jpg and flat_rot6.jpg were made once with Pillow, 100% quality and full
color resolution: 16x8, the left half (200, 40, 90), the right (30, 120, 220).
The second one has only an orientation tag more.
"""
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tests'))
from sample_tools import chunk, color, color16, color_float, grid, png, tiff

W, H = 7, 5
OPAQUE = {'B': 255, 'H': 65535, 'e': 1.0, 'f': 1.0}
DEPTHS = {'B': 'u8', 'H': 'u16', 'e': 'f16', 'f': 'f32'}
expected = {}


def write(name, data):
    with open(os.path.join(HERE, 'samples', name), 'wb') as f:
        f.write(data)


def fnv1a(data):
    value = 0xcbf29ce484222325
    for byte in data:
        value = (value ^ byte) * 0x100000001b3 % 2 ** 64
    return value


def expect(name, kind, rows):
    """rows have 1 to 4 values per pixel: gray, gray and alpha, RGB, RGBA."""
    data = b''
    for row in rows:
        for px in row:
            px = tuple(px)
            alpha = px[-1] if len(px) in (2, 4) else OPAQUE[kind]
            rgb = px[:3] if len(px) > 2 else px[:1] * 3
            data += struct.pack('<4' + kind, *rgb, alpha)
    expected[name] = '%dx%d %s %016x' % (len(rows[0]), len(rows),
                                         DEPTHS[kind], fnv1a(data))


def pick(rows, *channels):
    return [[tuple(px[c] for c in channels) for px in row] for row in rows]


def pack(kind, rows, order='>'):
    """One bytes object per row."""
    return [b''.join(struct.pack('%s%d%s' % (order, len(px), kind), *px)
                     for px in row) for row in rows]


# PNG.

def pack_bits(rows, bits):
    """Rows of numbers. The first pixel is in the highest bits."""
    out = []
    for row in rows:
        text = ''.join(format(v, '0%db' % bits) for v in row)
        text += '0' * (-len(text) % 8)
        out.append(bytes(int(text[n:n + 8], 2)
                         for n in range(0, len(text), 8)))
    return out


def add_png(name, kind, color_type, rows, extra=b''):
    write(name, png(W, H, 8 * struct.calcsize(kind), color_type,
                    pack(kind, rows), extra))
    expect(name, kind, rows)


for bits, func in ((1, lambda x, y: int((x + y * y) % 3 == 0)),
                   (4, lambda x, y: (x * 2 + y * 5) % 16)):
    rows = grid(W, H, func)
    name = 'gray%d.png' % bits
    write(name, png(W, H, bits, 0, pack_bits(rows, bits)))
    expect(name, 'B', [[(v * 255 // (2 ** bits - 1),) for v in row]
                       for row in rows])

u8, u16 = grid(W, H), grid(W, H, color16)
add_png('gray8.png', 'B', 0, pick(u8, 0))
add_png('gray8a.png', 'B', 4, pick(u8, 0, 3))
add_png('gray16a.png', 'H', 4, pick(u16, 0, 3))
add_png('rgb8.png', 'B', 2, pick(u8, 0, 1, 2))
add_png('rgb16.png', 'H', 2, pick(u16, 0, 1, 2))
# Linear, so applying it would change nearly every value.
add_png('rgb8_gamma.png', 'B', 2, pick(u8, 0, 1, 2),
        chunk(b'gAMA', struct.pack('>I', 100000)))
# Pixels of one color are transparent, and keep that color.
clear = color(2, 1)[:3]
rows = pick(u8, 0, 1, 2)
rows[3][4] = clear
rows[3][5] = clear[:2] + (clear[2] + 1,)
add_png('rgb8_trns.png', 'B', 2, rows,
        chunk(b'tRNS', struct.pack('>3H', *clear)))
expect('rgb8_trns.png', 'B',
       [[px + (0 if px == clear else 255,) for px in row] for row in rows])

# One byte differs from what the checksum is for. ImageIO shows wrong pixels
# without an error.
def damage(data, tag):
    pos = data.index(tag) + 4 + int.from_bytes(
        data[data.index(tag) - 4:data.index(tag)], 'big') // 2
    return data[:pos] + bytes([data[pos] ^ 0x10]) + data[pos + 1:]


text = chunk(b'tEXt', b'Comment\0This is only a comment.')
data = png(W, H, 8, 2, pack('B', pick(u8, 0, 1, 2)), text)
write('crc_pixels.png', damage(data, b'IDAT'))
expected['crc_pixels.png'] = 'error: the file is damaged'
# This has nothing to do with the pixels.
write('crc_text.png', damage(data, b'tEXt'))
expect('crc_text.png', 'B', pick(u8, 0, 1, 2))

# ImageIO returns the numbers and the palette for this one, not colors.
rows = grid(W, H, lambda x, y: (x + y * 3) % 5)
palette = [color(n, n)[:3] for n in range(5)]
write('palette4.png', png(W, H, 4, 3, pack_bits(rows, 4),
                          chunk(b'PLTE', b''.join(map(bytes, palette)))))
expect('palette4.png', 'B', [[palette[v] for v in row] for row in rows])

# Transparent everywhere. ImageIO returns black for these, but the colors have
# to be shown. The last color of the palette is opaque, but not used.
add_png('clear_rgba.png', 'B', 6, [[px[:3] + (0,) for px in row]
                                   for row in u8])
# All chunks are complete, but most pixels are missing.
data = zlib.compress(b''.join(b'\0' + bytes([9, 8, 7, 0] * W)
                              for _ in range(H)), 0)
write('clear_damaged.png', b'\x89PNG\r\n\x1a\n' +
      chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 6, 0, 0, 0)) +
      chunk(b'IDAT', data[:40]) + chunk(b'IEND', b''))
expected['clear_damaged.png'] = ('error: damaged, or not a supported kind of '
                                 'image')
rows = grid(W, H, lambda x, y: (x + y * 3) % 4)
write('clear_palette.png', png(W, H, 4, 3, pack_bits(rows, 4),
                               chunk(b'PLTE', b''.join(map(bytes, palette))) +
                               chunk(b'tRNS', bytes(4))))
expect('clear_palette.png', 'B',
       [[palette[v] + (0,) for v in row] for row in rows])
rows = [[clear] * W] * H
add_png('clear_trns.png', 'B', 2, rows,
        chunk(b'tRNS', struct.pack('>3H', *clear)))
expect('clear_trns.png', 'B', [[px + (0,) for px in row] for row in rows])


# TIFF.

def add_tiff(name, kind, rows, extra=None, order='<', error=None, **more):
    """error: for files that can't be shown."""
    data = b''.join(pack(kind, rows, order))
    write(name, tiff(W, H, 8 * struct.calcsize(kind), 3 if kind in 'ef' else 1,
                     data, samples=len(rows[0][0]), extra=extra, order=order,
                     **more))
    if error:
        expected[name] = 'error: ' + error
    else:
        expect(name, kind, rows)


PREMULTIPLIED, STRAIGHT = 1, 2
# Many colors are larger than their alpha. They have to stay like that.
add_tiff('u8_premul.tif', 'B', u8, PREMULTIPLIED)
add_tiff('u8_straight.tif', 'B', u8, STRAIGHT)
add_tiff('u16_be.tif', 'H', pick(u16, 0, 1, 2), order='>')

floats = grid(W, H, color_float)
floats[1][2] = (float('nan'), float('inf'), float('-inf'), 0.25)
floats[4][6] = (1000.0, -1000.0, 2.0 ** -20, 1.0)
add_tiff('f16.tif', 'e', pick(floats, 0, 1, 2))
add_tiff('f32a.tif', 'f', floats, STRAIGHT)
add_tiff('f32_premul.tif', 'f', floats, PREMULTIPLIED)

# One value after the colors is shown as alpha, also if it isn't marked as that.
for name, kind, func in (('8', 'B', color), ('16', 'H', color16),
                         ('f32', 'f', color_float)):
    rows = grid(W, H, func)
    add_tiff('extra_gray%s.tif' % name, kind, pick(rows, 0, 3), 0,
             photometric=1)
    add_tiff('extra_rgb%s.tif' % name, kind, rows)

# With more values, ImageIO returns black, mixes up the pixels or drops alpha.
error = "the TIFF has extra channels that macOS can't read correctly"
add_tiff('extra2_gray8.tif', 'B', pick(u8, 0, 1, 2), [0, 0], photometric=1,
         error=error)
add_tiff('extra2_rgb8.tif', 'B', pick(u8, 0, 1, 2, 3, 0), [0, 0], error=error)
add_tiff('extra2_rgb16.tif', 'H', pick(u16, 0, 1, 2, 3, 0), [0, 0], error=error)
add_tiff('extra2_second.tif', 'B', pick(u8, 0, 1, 2, 0, 3), [0, STRAIGHT],
         error=error)
add_tiff('extra2_f16.tif', 'e', pick(floats, 0, 1, 2, 3, 0), error=error)
add_tiff('extra2_cmyk.tif', 'B', pick(u8, 0, 1, 2, 3, 0, 1), photometric=5,
         error=error)
# Only this is right, but without the last value.
add_tiff('extra2_alpha.tif', 'B', pick(u8, 0, 1, 2, 3, 0), [STRAIGHT, 0])
expect('extra2_alpha.tif', 'B', u8)
# Contains a tag twice, so it isn't certain which one counts. ImageIO returns
# black.
add_tiff('tag_twice.tif', 'f', pick(floats, 0, 1, 2, 3, 0), [0, 0],
         more=[(259, 3, [1])],
         error='the directory of the TIFF is damaged or unusual')
# Both tags mean nothing here.
add_tiff('extra_empty.tif', 'B', pick(u8, 0, 1, 2), [])
add_tiff('rgb_colormap.tif', 'B', pick(u8, 0, 1, 2), colors=[0, 65535])

# 0 is white, like in scans of text.
gray = pick(u8, 0)
write('white0.tif', tiff(W, H, 8, 1, b''.join(pack('B', gray)), photometric=0,
                         samples=1))
expect('white0.tif', 'B', [[(255 - v,) for v, in row] for row in gray])

# ImageIO doesn't say so for this one.
rows = pick(u8, 0, 3)
write('white0_alpha.tif', tiff(W, H, 8, 1, b''.join(pack('B', rows)),
                               photometric=0, samples=2, extra=STRAIGHT))
expect('white0_alpha.tif', 'B', [[(255 - v, a) for v, a in row]
                                 for row in rows])

# An old number for Deflate. ImageIO says that 0 is white, but it isn't.
rows = pick(u8, 0)
data = zlib.compress(b''.join(pack('B', rows)), 0)
write('gray_deflate.tif', tiff(W, H, 8, 1, data, photometric=1, samples=1,
                               compression=32946))
expect('gray_deflate.tif', 'B', rows)

# All values of one channel after another. ImageIO returns no alpha for these.
def planar(rows):
    return bytes(px[c] for c in range(len(rows[0][0])) for row in rows
                 for px in row)


rows = pick(u8, 0, 1, 2)
write('planar_rgb.tif', tiff(W, H, 8, 1, planar(rows), planes=3))
expect('planar_rgb.tif', 'B', rows)
write('planar_rgba.tif', tiff(W, H, 8, 1, planar(u8), samples=4,
                              extra=STRAIGHT, planes=4))
expected['planar_rgba.tif'] = ("error: alpha stored separately from the "
                               "colors isn't supported")

# ImageIO swaps red and blue in these.
write('ycbcr.tif', tiff(W, H, 8, 1, b''.join(pack('B', rows)), photometric=6))
expected['ycbcr.tif'] = "error: YCbCr is only supported in JPG compression"

# ImageIO returns these as if they were unsigned.
write('signed.tif', tiff(W, H, 8, 2, b''.join(pack('B', rows))))
expected['signed.tif'] = "error: signed values aren't supported"

# Palettes have 16 bits. ImageIO rounds the colors of the first kind wrongly.
palette = [(0xae, 0x59, 0x2f)] + [color(n, 3)[:3] for n in range(15)]
rows = grid(W, H, lambda x, y: (x * 3 + y * 5) % 16)
for name, factor, order, big in (('palette257.tif', 257, '>', False),
                                 ('palette256.tif', 256, '<', False),
                                 ('palette_big.tif', 257, '<', True),
                                 # Some old programs forgot the 16 bits.
                                 ('palette_8bit.tif', 1, '<', False)):
    colors = [px[c] * factor for c in range(3) for px in palette]
    write(name, tiff(W, H, 4, 1, b''.join(pack_bits(rows, 4)), photometric=3,
                     samples=1, order=order, colors=colors, big=big))
    expect(name, 'B', [[palette[v] for v in row] for row in rows])

# ImageIO returns the packed bits of these as if they were 16-bit values.
rows = grid(W, H, lambda x, y: (color(x, y)[0] * 37 + 5) % 1024)
write('u10.tif', tiff(W, H, 10, 1, b''.join(pack_bits(rows, 10)),
                      photometric=1, samples=1))
expected['u10.tif'] = "error: macOS can't read 10 bits per channel correctly"

flat = b''.join(pack('B', u8))
write('cmyk.tif', tiff(W, H, 8, 1, flat, photometric=5, samples=4))
write('lab.tif', tiff(W, H, 8, 1, b''.join(pack('B', pick(u8, 0, 1, 2))),
                      photometric=8))


# BMP. Stores BGR, the last row first. Unused bytes aren't 0.

def bmp(bits, rows, masks=()):
    """masks: which bits are red, green and blue."""
    data = b''.join(row + b'\xee' * (-len(row) % 4) for row in rows[::-1])
    start = 54 + 4 * len(masks)
    return (struct.pack('<2sIHHI', b'BM', start + len(data), 0, 0, start) +
            struct.pack('<IiiHHIIiiII', 40, W, H, 1, bits, 3 if masks else 0,
                        len(data), 2835, 2835, 0, 0) +
            struct.pack('<%dI' % len(masks), *masks) + data)


write('rgb.bmp', bmp(24, pack('B', pick(u8, 2, 1, 0))))
write('rgbx.bmp', bmp(32, pack('B', pick(u8, 2, 1, 0, 3))))
for name in ('rgb.bmp', 'rgbx.bmp'):
    expect(name, 'B', pick(u8, 0, 1, 2))

# ImageIO reduces 10 bits to 8, and is wrong by up to 22 with these masks for 5.
# It is right with 6 for green.
for name, kind, sizes in (('rgb10.bmp', 'I', (10, 10, 10)),
                          ('rgb555.bmp', 'H', (5, 5, 5)),
                          ('rgb565.bmp', 'H', (5, 6, 5))):
    shifts = (sizes[1] + sizes[2], sizes[2], 0)
    most = [2 ** size - 1 for size in sizes]
    rows = [[tuple(v % (m + 1) for v, m in zip(px, most)) for px in row]
            for row in u16]
    packed = [[(sum(v << s for v, s in zip(px, shifts)),) for px in row]
              for row in rows]
    write(name, bmp(8 * struct.calcsize(kind), pack(kind, packed, '<'),
                    [m << s for m, s in zip(most, shifts)]))
    expected[name] = ("error: macOS can't read BMPs with these color masks "
                      "correctly")
expect('rgb565.bmp', 'B', [[tuple((v * 510 + m) // (2 * m)
                                  for v, m in zip(px, most)) for px in row]
                           for row in rows])


# PSD. ImageIO opens it, but multiplies the colors by alpha.
write('alpha.psd', struct.pack('>4sH6xHIIHH', b'8BPS', 1, 4, H, W, 8, 3) +
      bytes(4 * 3 + 2) + planar(u8))
expected['alpha.psd'] = 'error: not a supported image'


# GIF. No transparent pixels, because ImageIO returns black for them.

def gif_frame(indices):
    """Indices are below 64. There are too few of them for 8-bit codes."""
    codes = [64] + indices + [65]
    value = sum(code << 7 * n for n, code in enumerate(codes))
    data = value.to_bytes((7 * len(codes) + 7) // 8, 'little')
    return (struct.pack('<BHHHHB', 0x2c, 0, 0, W, H, 0) +
            bytes([6, len(data)]) + data + b'\0')


def gif(frames):
    palette = b''.join(bytes(px[:3]) for row in u8 for px in row)
    out = struct.pack('<6sHHBBB', b'GIF89a', W, H, 0xf5, 0, 0)
    out += palette.ljust(64 * 3, b'\0')
    for frame in frames:
        # Shown for 0.1 s.
        out += b'\x21\xf9\x04' + struct.pack('<BHB', 0, 10, 0) + b'\0'
        out += gif_frame(frame)
    return out + b';'


first = list(range(W * H))
write('rgb.gif', gif([first]))
write('anim.gif', gif([first, first[::-1]]))
for name in ('rgb.gif', 'anim.gif'):
    expect(name, 'B', pick(u8, 0, 1, 2))


with open(os.path.join(HERE, 'expected.txt'), 'w', newline='\n') as f:
    for name in sorted(expected):
        f.write('%s %s\n' % (name, expected[name]))
