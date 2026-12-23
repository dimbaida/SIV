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


# TIFF.

def tiff(w, h, bits, sample_format, data, orientation=1, photometric=2,
         samples=3, extra=None, order='<', planes=1, colors=None,
         big=False, compression=1, more=()):
    """extra: what the values after the colors are, one number or a list. 1 is
    premultiplied alpha, 2 is straight alpha, 0 is anything. planes: 1, or
    samples if data has all values of one channel after another. colors: the
    palette, all red values first. big: BigTIFF.
    compression: how data is compressed already, 1 is not at all. more: tags
    to add, like those below."""
    SHORT, LONG = 3, 4
    tags = [
        (256, SHORT, [w]), (257, SHORT, [h]), (258, SHORT, [bits] * samples),
        (259, SHORT, [compression]), (262, SHORT, [photometric]),
        (273, LONG, [0] * planes),
        (274, SHORT, [orientation]), (277, SHORT, [samples]),
        (278, SHORT, [h]), (279, LONG, [len(data) // planes] * planes),
    ]
    if planes > 1:
        tags.append((284, SHORT, [2]))
    if colors:
        tags.append((320, SHORT, colors))
    if extra is not None:
        tags.append((338, SHORT, extra if isinstance(extra, list) else [extra]))
    tags.append((339, SHORT, [sample_format] * samples))
    tags = sorted(tags + list(more), key=lambda tag: tag[0])

    # Values that don't fit into their entry follow the tags, then the pixels.
    # BigTIFF has 64 bits for positions, counts and values.
    start, count, entry, wide = (16, 'Q', 20, 'Q') if big else (8, 'H', 12, 'I')
    room = struct.calcsize(wide)
    end = start + struct.calcsize(count) + entry * len(tags) + room
    pixels = end + sum(size for size in (
        len(values) * (4 if kind == LONG else 2) for _, kind, values in tags)
        if size > room)
    entries, more = b'', b''
    for tag, kind, values in tags:
        if tag == 273:
            values = [pixels + n * (len(data) // planes)
                      for n in range(planes)]
        field = struct.pack('%s%d%s' % (order, len(values),
                                        'HI'[kind == LONG]), *values)
        if len(field) > room:
            more += field
            field = struct.pack(order + wide, end + len(more) - len(field))
        entries += struct.pack(order + 'HH' + wide, tag, kind, len(values))
        entries += field.ljust(room, b'\0')
    head = b'II' if order == '<' else b'MM'
    if big:
        head += struct.pack(order + 'HHHQ', 43, 8, 0, start)
    else:
        head += struct.pack(order + 'HI', 42, start)
    return (head + struct.pack(order + count, len(tags)) + entries +
            bytes(room) + more + data)
