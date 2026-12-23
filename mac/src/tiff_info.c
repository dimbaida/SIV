#include <string.h>

#include "tiff_info.h"

struct reader {
    const uint8_t *data;
    size_t size;
    bool big_endian;
};

enum {
    WIDTH, HEIGHT, BITS, COMPRESSION, PHOTOMETRIC, SAMPLES, PLANES,
    COLOR_MAP, EXTRA, FORMAT, FIELD_COUNT,
};

static const uint16_t tags[FIELD_COUNT] = {
    [WIDTH] = 256, [HEIGHT] = 257, [BITS] = 258, [COMPRESSION] = 259,
    [PHOTOMETRIC] = 262, [SAMPLES] = 277, [PLANES] = 284, [COLOR_MAP] = 320,
    [EXTRA] = 338, [FORMAT] = 339,
};

// The values of a tag. They are inside the file.
struct field {
    size_t pos;
    size_t count; // 0 if the tag is missing
    int bytes;    // of one value
};

static bool inside(const struct reader *r, uint64_t pos, uint64_t len)
{
    return pos <= r->size && len <= r->size - pos;
}

// The bytes must be inside the file.
static uint64_t get(const struct reader *r, size_t pos, int bytes)
{
    uint64_t v = 0;
    for (int n = 0; n < bytes; n++)
        v = v << 8 | r->data[pos + (r->big_endian ? n : bytes - 1 - n)];
    return v;
}

static uint64_t value(const struct reader *r, const struct field *f, size_t n)
{
    return get(r, f->pos + n * f->bytes, f->bytes);
}

// The first value, or missing if there is none. False if it is too large.
static bool get_single(const struct reader *r, const struct field *f,
                       int missing, int *out)
{
    uint64_t v = f->count ? value(r, f, 0) : (uint64_t)missing;
    *out = (int)(v & 0xffff);
    return v <= 0xffff;
}

// The value of all channels. Returns 0 if they differ.
static int get_common(const struct reader *r, const struct field *f)
{
    // 1 is what counts without the tag, for both tags that this is for.
    uint64_t first = f->count ? value(r, f, 0) : 1;
    for (size_t n = 1; n < f->count; n++) {
        if (value(r, f, n) != first)
            return 0;
    }
    return first <= 0xffff ? (int)first : 0;
}

// Looks up all tags needed here. Others can contain anything.
static bool find_fields(const struct reader *r, struct field *fields)
{
    // BigTIFF has 64 bits for positions, counts and values.
    if (!inside(r, 0, 8))
        return false;
    uint64_t version = get(r, 2, 2);
    if (version != 42 && version != 43)
        return false;
    bool big = version == 43;
    int wide = big ? 8 : 4, count_bytes = big ? 8 : 2;
    int entry_bytes = 4 + 2 * wide;
    if (big && (!inside(r, 0, 16) || get(r, 4, 2) != 8 || get(r, 6, 2) != 0))
        return false;

    uint64_t pos = get(r, big ? 8 : 4, wide);
    if (!inside(r, pos, count_bytes))
        return false;
    uint64_t entries = get(r, pos, count_bytes);
    pos += count_bytes;
    if (entries > (r->size - pos) / entry_bytes)
        return false;

    for (; entries-- > 0; pos += entry_bytes) {
        int tag = (int)get(r, pos, 2), type = (int)get(r, pos + 2, 2);
        size_t n = 0;
        while (n < FIELD_COUNT && tags[n] != tag)
            n++;
        if (n == FIELD_COUNT)
            continue;
        // Programs disagree about which one counts if there are two.
        struct field *f = &fields[n];
        if (f->count)
            return false;

        // BYTE, SHORT, LONG and LONG8
        int bytes = type == 1 ? 1 : type == 3 ? 2 : type == 4 ? 4 :
                    type == 16 && big ? 8 : 0;
        uint64_t count = get(r, pos + 4, wide);
        if (n == EXTRA && !count)
            continue; // the same as without the tag
        if (!bytes || !count || count > r->size / bytes)
            return false;
        // Few values are in the entry itself.
        uint64_t at = pos + 4 + wide;
        if (count * bytes > (uint64_t)wide)
            at = get(r, at, wide);
        if (!inside(r, at, count * bytes))
            return false;
        *f = (struct field){(size_t)at, (size_t)count, bytes};
    }
    return true;
}

bool tiff_info_read(const void *data, size_t size, struct tiff_info *info)
{
    struct reader r = {.data = data, .size = size};
    struct field fields[FIELD_COUNT] = {0};
    *info = (struct tiff_info){0};
    if (size < 2 || (memcmp(data, "II", 2) && memcmp(data, "MM", 2)))
        return false;
    r.big_endian = r.data[0] == 'M';
    if (!find_fields(&r, fields) || !fields[WIDTH].count ||
        !fields[HEIGHT].count || !fields[PHOTOMETRIC].count)
        return false;

    uint64_t w = value(&r, &fields[WIDTH], 0);
    uint64_t h = value(&r, &fields[HEIGHT], 0);
    if (w > UINT32_MAX || h > UINT32_MAX)
        return false;
    info->w = (uint32_t)w;
    info->h = (uint32_t)h;

    int planes;
    if (!get_single(&r, &fields[COMPRESSION], 1, &info->compression) ||
        !get_single(&r, &fields[PHOTOMETRIC], 0, &info->photometric) ||
        !get_single(&r, &fields[SAMPLES], 1, &info->samples) ||
        !get_single(&r, &fields[PLANES], 1, &planes) ||
        info->samples < 1 || planes < 1 || planes > 2)
        return false;
    info->separate = planes == 2;
    info->bits = get_common(&r, &fields[BITS]);
    info->sample_format = get_common(&r, &fields[FORMAT]);

    for (size_t n = 0; n < fields[EXTRA].count; n++) {
        uint64_t extra = value(&r, &fields[EXTRA], n);
        bool alpha = extra == 1 || extra == 2;
        info->has_alpha |= alpha;
        info->alpha_first |= alpha && n == 0;
    }

    // All red values, then all green and blue ones. Other images can have one
    // too, which means nothing.
    const struct field *map = &fields[COLOR_MAP];
    if (info->photometric == 3 && map->count) {
        size_t colors = map->count / 3;
        if (map->bytes != 2 || map->count % 3 || colors > 256)
            return false;
        info->colors = (int)colors;
        for (size_t n = 0; n < map->count; n++) {
            info->palette[n / colors][n % colors] =
                (uint16_t)value(&r, map, n);
        }
    }
    return true;
}
