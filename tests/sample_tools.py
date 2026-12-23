"""Pixels and file writers for make_samples.py here and in mac/tests."""
import struct
import zlib


def color(x, y):
    """RGBA, different in every channel and pixel of the small images here."""
    return (10 + x * 7 + y * 23, 250 - x * 5 - y * 27, 3 + x * 11 + y * 13,
            x * 19 + y * 3)


def color16(x, y):
    """Both bytes matter, and rounding to 8 bits and back changes them."""
    return tuple(v * 256 + (v * 37 + c * 91 + 5) % 256
                 for c, v in enumerate(color(x, y)))


def color_float(x, y):
    """Also less than 0 and more than 1."""
    return tuple((v - 40) / 96 for v in color(x, y))


def grid(w, h, func=color):
    return [[func(x, y) for x in range(w)] for y in range(h)]


# PNG. Not compressed, because zlib versions compress differently.

def chunk(tag, data):
    return (struct.pack('>I', len(data)) + tag + data +
            struct.pack('>I', zlib.crc32(tag + data)))


def png(w, h, bits, kind, rows, extra=b''):
    data = zlib.compress(b''.join(b'\0' + row for row in rows), 0)
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, bits, kind, 0, 0,
                                       0)) +
            extra + chunk(b'IDAT', data) + chunk(b'IEND', b''))


# TIFF, not compressed.

def tiff(w, h, bits, sample_format, data, orientation=1, photometric=2,
         samples=3, extra=None, order='<'):
    """extra: 1 is premultiplied alpha, 2 is straight alpha."""
    SHORT, LONG = 3, 4
    tags = [
        (256, SHORT, [w]), (257, SHORT, [h]), (258, SHORT, [bits] * samples),
        (259, SHORT, [1]), (262, SHORT, [photometric]), (273, LONG, [0]),
        (274, SHORT, [orientation]), (277, SHORT, [samples]),
        (278, SHORT, [h]), (279, LONG, [len(data)]),
    ]
    if extra:
        tags.append((338, SHORT, [extra]))
    tags.append((339, SHORT, [sample_format] * samples))

    # Values that don't fit into their entry follow the tags, then the pixels.
    end = 8 + 2 + 12 * len(tags) + 4
    pixels = end + (2 * 2 * samples if samples > 2 else 0)
    entries, more = b'', b''
    for tag, kind, values in tags:
        if tag == 273:
            values = [pixels]
        field = struct.pack('%s%d%s' % (order, len(values),
                                        'HI'[kind == LONG]), *values)
        if len(field) > 4:
            more += field
            field = struct.pack(order + 'I', end + len(more) - len(field))
        entries += struct.pack(order + 'HHI', tag, kind, len(values))
        entries += field.ljust(4, b'\0')
    return ((b'II*\0' if order == '<' else b'MM\0*') +
            struct.pack(order + 'IH', 8, len(tags)) + entries + bytes(4) +
            more + data)
