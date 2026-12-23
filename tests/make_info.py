"""Writes the samples in info/, for the file information. They are committed,
so this is only needed to change them. It needs nothing but Python 3:

    python3 tests/make_info.py

The result is always the same. Camera and other metadata are invented. The
pixels don't matter, so the images are 4x3.

plain, s420, s422, gray and progressive.jpg aren't written here, only read.
They were made once with ImageMagick:

    m() { out=$1; shift; magick -size 4x3 gradient:red-blue -depth 8 -strip \\
        -quality 90 "$@" $out; }
    m plain.jpg -sampling-factor 4:4:4
    m s420.jpg -sampling-factor 4:2:0
    m s422.jpg -sampling-factor 4:2:2
    m gray.jpg -colorspace Gray
    m progressive.jpg -sampling-factor 4:4:4 -interlace JPEG
"""
import os
import struct
import sys
import zlib

sys.dont_write_bytecode = True
from sample_tools import chunk, color, color16, color_float, grid, png, tiff

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'info')
W, H = 4, 3


def write(name, data):
    with open(os.path.join(DIR, name), 'wb') as f:
        f.write(data)


# ICC profiles. Only desc and the curves matter here, the other tags are there
# to make them complete.

def fixed(*values):
    return b''.join(struct.pack('>i', round(v * 65536)) for v in values)


def xyz(*values):
    return b'XYZ \0\0\0\0' + fixed(*values)


def mluc(text):
    data = text.encode('utf-16-be')
    return (b'mluc\0\0\0\0' + struct.pack('>II', 1, 12) + b'enUS' +
            struct.pack('>II', len(data), 28) + data)


def desc(text):
    data = text.encode('ascii') + b'\0'
    # The Unicode and ScriptCode names are empty.
    return (b'desc\0\0\0\0' + struct.pack('>I', len(data)) + data +
            bytes(4 + 4 + 2 + 1 + 67))


def curv(*values):
    return b'curv\0\0\0\0' + struct.pack('>I%dH' % len(values), len(values),
                                         *values)


def para(kind, *values):
    return b'para\0\0\0\0' + struct.pack('>HH', kind, 0) + fixed(*values)


def profile(version, name, text, curve):
    tags = [
        (b'desc', name), (b'cprt', text), (b'wtpt', xyz(.9642, 1, .8249)),
        (b'rXYZ', xyz(.436, .2225, .0139)), (b'gXYZ', xyz(.3851, .7169, .0971)),
        (b'bXYZ', xyz(.1431, .0606, .7142)), (b'rTRC', curve),
        (b'gTRC', curve), (b'bTRC', curve),
    ]
    table, data, offsets = b'', b'', {}
    start = 128 + 4 + 12 * len(tags)
    for tag, value in tags:
        # The curves are stored once.
        if value not in offsets:
            offsets[value] = start + len(data)
            data += value + bytes(-len(value) % 4)
        table += tag + struct.pack('>II', offsets[value], len(value))
    head = (struct.pack('>I4xI', start + len(data), version) +
            b'mntrRGB XYZ ' + struct.pack('>6H', 2020, 1, 2, 3, 4, 5) +
            b'acsp' + bytes(28) + fixed(.9642, 1, .8249))
    return head.ljust(128, b'\0') + struct.pack('>I', len(tags)) + table + data


NO_RIGHTS = b'text\0\0\0\0No copyright\0'
# 563/256 is the gamma of Adobe RGB.
ICC_V2 = profile(0x02400000, desc('Test Profile v2'), NO_RIGHTS, curv(563))
# "Test" and the same word in Cyrillic.
ICC_V4 = profile(0x04300000, mluc('Test Profile \u0422\u0435\u0441\u0442'),
                 mluc('No copyright'),
                 para(3, 2.4, 1 / 1.055, .055 / 1.055, 1 / 12.92, .04045))
ICC_TABLE = profile(
    0x02400000, desc('Test Table Profile'), NO_RIGHTS,
    curv(*(round((n / 1023) ** 1.8 * 65535) for n in range(1024))))


# PNG.

def rgb(rows):
    return [bytes(v for px in row for v in px[:3]) for row in rows]


def iccp(data):
    return chunk(b'iCCP', b'test\0\0' + zlib.compress(data, 0))


RGB_ROWS = rgb(grid(W, H))
SRGB_GAMMA = chunk(b'gAMA', struct.pack('>I', 45455))

write('plain.png', png(W, H, 8, 2, RGB_ROWS))
write('icc_v2.png', png(W, H, 8, 2, RGB_ROWS, iccp(ICC_V2)))
write('icc_v4.png', png(W, H, 8, 2, RGB_ROWS, iccp(ICC_V4)))
write('srgb.png', png(
    W, H, 8, 3, [bytes(range(y, y + W)) for y in range(H)],
    chunk(b'sRGB', b'\0') + SRGB_GAMMA +
    chunk(b'PLTE', bytes(v for n in range(W + H - 1)
                         for v in color(n, n)[:3]))))
write('gamma.png', png(W, H, 8, 0,
                       [bytes(color(x, y)[0] for x in range(W))
                        for y in range(H)], SRGB_GAMMA))
# Display P3 primaries, sRGB curve, RGB, full range.
write('cicp.png', png(
    W, H, 16, 2,
    [b''.join(struct.pack('>3H', *px[:3]) for px in row)
     for row in grid(W, H, color16)],
    chunk(b'cICP', bytes([12, 13, 0, 1]))))


def adam7(rows):
    """The seven passes of an interlaced PNG. rows: pixels as bytes."""
    data = b''
    for x0, y0, dx, dy in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8),
                           (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2),
                           (0, 1, 1, 2)):
        for row in rows[y0::dy]:
            if row[x0::dx]:
                data += b'\0' + b''.join(row[x0::dx])
    return data


write('interlaced.png', b'\x89PNG\r\n\x1a\n' +
      chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 16, 6, 0, 0, 1)) +
      chunk(b'IDAT', zlib.compress(adam7(
          [[struct.pack('>4H', *px) for px in row]
           for row in grid(W, H, color16)]), 0)) +
      chunk(b'IEND', b''))


# TIFF directories, also the form of EXIF data. Little-endian.

ASCII, SHORT, LONG, RATIONAL, UNDEFINED = 2, 3, 4, 5, 7


def ifd(tags, at):
    """A directory that starts at position at, followed by the values that
    don't fit into it. tags: (tag, kind, values), sorted by tag."""
    end = at + 2 + 12 * len(tags) + 4
    entries, more = b'', b''
    for tag, kind, values in tags:
        if kind == ASCII:
            field = values.encode('ascii') + b'\0'
        elif kind == UNDEFINED:
            field = values
        elif kind == RATIONAL:
            field = b''.join(struct.pack('<II', *v) for v in values)
        else:
            field = struct.pack('<%d%s' % (len(values), 'HI'[kind == LONG]),
                                *values)
        count = len(field) // {SHORT: 2, LONG: 4, RATIONAL: 8}.get(kind, 1)
        if len(field) > 4:
            position = end + len(more)
            more += field + bytes(len(field) % 2)
            field = struct.pack('<I', position)
        entries += struct.pack('<HHI', tag, kind, count) + field.ljust(4, b'\0')
    return struct.pack('<H', len(tags)) + entries + bytes(4) + more


TIFF_HEAD = b'II' + struct.pack('<HI', 42, 8)


def rgb_tiff(tags, data, offset_tag):
    """An RGB image. offset_tag gets the position of data."""
    tags = [(256, SHORT, [W]), (257, SHORT, [H]), (258, SHORT, [8] * 3),
            (262, SHORT, [2]), (277, SHORT, [3]), (284, SHORT, [1])] + tags

    def directory(position):
        return ifd(sorted(tags + [(offset_tag, LONG, [position])]), 8)

    return TIFF_HEAD + directory(8 + len(directory(0))) + data


PIXELS = b''.join(RGB_ROWS)
write('icc_table.tif', rgb_tiff(
    [(259, SHORT, [1]), (278, SHORT, [H]), (279, LONG, [len(PIXELS)]),
     (34675, UNDEFINED, ICC_TABLE)], PIXELS, 273))


def lzw(data):
    """Only single bytes as codes, and cleared before they need 10 bits."""
    codes = []
    for n in range(0, len(data), 250):
        codes += [256] + list(data[n:n + 250])
    codes.append(257)
    bits = ''.join(format(code, '09b') for code in codes)
    bits += '0' * (-len(bits) % 8)
    return int(bits, 2).to_bytes(len(bits) // 8, 'big')


# One tile, larger than the image, with differences to the pixel on the left.
TILE = 16
tile = [bytes(v & 255 for x in range(TILE) for v in color(x, y)[:3])
        for y in range(TILE)]
data = lzw(b''.join(
    bytes((v - (row[n - 3] if n >= 3 else 0)) & 255 for n, v in enumerate(row))
    for row in tile))
write('lzw_tiled.tif', rgb_tiff(
    [(259, SHORT, [5]), (317, SHORT, [2]), (322, SHORT, [TILE]),
     (323, SHORT, [TILE]), (325, LONG, [len(data)])], data, 324))

write('planar.tif', tiff(
    W, H, 8, 1,
    bytes(px[c] for c in range(3) for row in grid(W, H) for px in row),
    planes=3))
write('float.tif', tiff(
    W, H, 32, 3,
    b''.join(struct.pack('<3f', *px[:3])
             for row in grid(W, H, color_float) for px in row)))


# JPEG.

def read(name):
    with open(os.path.join(DIR, name), 'rb') as f:
        return f.read()


def segment(marker, data):
    return bytes([0xff, marker]) + struct.pack('>H', len(data) + 2) + data


PLAIN = read('plain.jpg')
# The start of the image and the JFIF segment, then the rest.
JFIF_END = 4 + struct.unpack('>H', PLAIN[4:6])[0]
assert PLAIN[2:4] == b'\xff\xe0'


def icc_segment(number, count, data):
    return segment(0xe2, b'ICC_PROFILE\0' + bytes([number, count]) + data)


write('icc.jpg', PLAIN[:JFIF_END] + icc_segment(1, 1, ICC_V2) +
      PLAIN[JFIF_END:])
part = len(ICC_TABLE) // 3 + 1
write('icc_parts.jpg', PLAIN[:JFIF_END] +
      b''.join(icc_segment(n, 3, ICC_TABLE[(n - 1) * part:n * part])
               for n in (3, 1, 2)) +
      PLAIN[JFIF_END:])


def exif():
    photo = [
        (33434, RATIONAL, [(1, 250)]), (33437, RATIONAL, [(28, 10)]),
        (34855, SHORT, [100]), (36864, UNDEFINED, b'0230'),
        (36867, ASCII, '2020:01:02 03:04:05'), (37386, RATIONAL, [(35, 1)]),
        # 2 is Adobe RGB to some cameras.
        (40961, SHORT, [2]),
    ]

    def main(position):
        return ifd([
            (272, ASCII, 'Test Camera'), (274, SHORT, [6]),
            (282, RATIONAL, [(300, 1)]), (283, RATIONAL, [(300, 1)]),
            (296, SHORT, [2]), (305, ASCII, 'Test Software 1.0'),
            (34665, LONG, [position]),
        ], 8)

    position = 8 + len(main(0))
    return TIFF_HEAD + main(position) + ifd(photo, position)


# Without the JFIF segment, like a camera, or its density could count.
write('exif.jpg', PLAIN[:2] + segment(0xe1, b'Exif\0\0' + exif()) +
      PLAIN[JFIF_END:])


# GIF with three frames. Codes stay 3 bits because of the clear codes.

def gif_lzw(pixels):
    codes = []
    for n in range(0, len(pixels), 2):
        codes += [4] + list(pixels[n:n + 2])
    codes.append(5)
    value = sum(code << 3 * n for n, code in enumerate(codes))
    data = value.to_bytes((3 * len(codes) + 7) // 8, 'little')
    return b'\2' + bytes([len(data)]) + data + b'\0'


write('anim.gif',
      b'GIF89a' + struct.pack('<HHBBB', W, H, 0x91, 0, 0) +
      bytes(v for n in range(4) for v in color(n, n)[:3]) +
      b''.join(b'!\xf9\4' + struct.pack('<BHB', 0, 10, 0) + b'\0' +
               b',' + struct.pack('<HHHHB', 0, 0, W, H, 0) +
               gif_lzw(bytes((n + frame) % 4 for n in range(W * H)))
               for frame in range(3)) +
      b';')


# BMP. Rows bottom to top, BGR, and no resolution.

data = b''.join(bytes(v for r, g, b, _ in row for v in (b, g, r))
                for row in grid(W, H)[::-1])
write('rgb.bmp',
      b'BM' + struct.pack('<IHHI', 54 + len(data), 0, 0, 54) +
      struct.pack('<IiiHHIIiiII', 40, W, H, 1, 24, 0, len(data), 0, 0, 0, 0) +
      data)


# TGA.

def tga(data):
    return struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, W, H, 24,
                       0x20) + data


BGR = bytes(v for row in grid(W, H) for r, g, b, _ in row for v in (b, g, r))
# A version 2 file: the extension area has gamma 22/10 at offset 478.
extension = (struct.pack('<H', 495).ljust(478, b'\0') +
             struct.pack('<HH', 22, 10))
write('gamma.tga', tga(BGR) + extension.ljust(495, b'\0') +
      struct.pack('<II', len(tga(BGR)), 0) + b'TRUEVISION-XFILE.\0')
# Just less than 2 KB. What follows the pixels doesn't matter.
write('size_2047.tga', tga(BGR).ljust(2047, b'\0'))


# Radiance. Rows as narrow as these aren't compressed.

write('text.hdr',
      b'#?RADIANCE\n'
      b'SOFTWARE=Test Software 1.0\n'
      b'EXPOSURE=0.5\n'
      b'PRIMARIES=0.64 0.33 0.3 0.6 0.15 0.06 0.3333 0.3333\n'
      b'VIEW=This line is longer than the 72 characters that are shown of a '
      b'value, so its end is cut\n'
      b'FORMAT=32-bit_rle_rgbe\n'
      b'\n'
      b'-Y 3 +X 4\n' +
      b''.join(bytes(color(x, y)[:3] + (128,))
               for y in range(H) for x in range(W)))


# "Test" in Cyrillic as UTF-8, a byte that is never valid in UTF-8, and "end".
UTF8_TEXT = '\u0422\u0435\u0441\u0442 '.encode() + b'\xff end'
write('utf8.hdr',
      b'#?RADIANCE\nOWNER=' + UTF8_TEXT + b'\nFORMAT=32-bit_rle_rgbe\n\n'
      b'-Y 3 +X 4\n' + bytes(4 * W * H))


# EXR, not compressed.

def attribute(name, kind, value):
    return (name.encode() + b'\0' + kind.encode() + b'\0' +
            struct.pack('<i', len(value)) + value)


def exr(more):
    """more: attributes after the required ones."""
    channels = b''.join(name + b'\0' + struct.pack('<iB3xii', 1, 0, 1, 1)
                        for name in (b'B', b'G', b'R')) + b'\0'
    window = struct.pack('<4i', 0, 0, W - 1, H - 1)
    head = (
        struct.pack('<II', 20000630, 2) +
        attribute('channels', 'chlist', channels) +
        attribute('compression', 'compression', b'\0') +
        attribute('dataWindow', 'box2i', window) +
        attribute('displayWindow', 'box2i', window) +
        attribute('lineOrder', 'lineOrder', b'\0') +
        attribute('pixelAspectRatio', 'float', struct.pack('<f', 1)) +
        attribute('screenWindowCenter', 'v2f', struct.pack('<2f', 0, 0)) +
        attribute('screenWindowWidth', 'float', struct.pack('<f', 1)) +
        more + b'\0')
    line = struct.pack('<%de' % (3 * W), *(n / 16 for n in range(3 * W)))
    start = len(head) + 8 * H
    size = 8 + len(line)
    return (head +
            b''.join(struct.pack('<Q', start + y * size) for y in range(H)) +
            b''.join(struct.pack('<ii', y, len(line)) + line
                     for y in range(H)))


write('attributes.exr', exr(
    # Primaries that are none of the known ones.
    attribute('chromaticities', 'chromaticities', struct.pack(
        '<8f', .7, .3, .2, .7, .15, .05, .33, .34)) +
    # 20 attributes. They are shown in the order of their names, so one
    # of each type that is shown comes first, before the limit of 16.
    attribute('testString', 'string', b'Test comment') +
    attribute('testFloat', 'float', struct.pack('<f', 0.004)) +
    attribute('testInt', 'int', struct.pack('<i', -100)) +
    attribute('testV2f', 'v2f', struct.pack('<2f', 1.5, -2.25)) +
    attribute('testV3f', 'v3f', struct.pack('<3f', .1, 2, 3e6)) +
    attribute('testV2i', 'v2i', struct.pack('<2i', 1920, -1080)) +
    attribute('testRational', 'rational', struct.pack('<iI', 24000,
                                                      1001)) +
    b''.join(attribute('zExtraAttribute%02d' % n, 'int',
                       struct.pack('<i', n)) for n in range(1, 14))))
write('utf8.exr', exr(attribute('owner', 'string', UTF8_TEXT)))
