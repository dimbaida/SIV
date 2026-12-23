#include <string.h>

#include "tiff_info.h"

// More entries or values than this are damaged. Like the limit of libtiff for
// entries, and nothing has more channels.
#define MAX_COUNT 0xffff

struct reader {
    const struct source *src;
    bool big_endian;
    bool failed;   // something couldn't be read
    bool searched; // the whole directory
};

enum {
    WIDTH, HEIGHT, BITS, COMPRESSION, PHOTOMETRIC, SAMPLES, PLANES,
    COLOR_MAP, EXTRA, FORMAT,
    // The image can be decoded without these.
    PREDICTOR, TILE_WIDTH, PROFILE, FIELD_COUNT,
    FIRST_OPTIONAL = PREDICTOR,
};

static const uint16_t tags[FIELD_COUNT] = {
    [WIDTH] = 256, [HEIGHT] = 257, [BITS] = 258, [COMPRESSION] = 259,
    [PHOTOMETRIC] = 262, [SAMPLES] = 277, [PLANES] = 284, [COLOR_MAP] = 320,
    [EXTRA] = 338, [FORMAT] = 339, [PREDICTOR] = 317, [TILE_WIDTH] = 322,
    [PROFILE] = 34675,
};

// The values of a tag. They are inside the file.
struct field {
    uint64_t pos;
    uint64_t count; // 0 if the tag is missing
    int bytes;      // of one value
    bool seen;      // also if it is damaged
};

static bool inside(const struct reader *r, uint64_t pos, uint64_t len)
{
    return pos <= r->src->size && len <= r->src->size - pos;
}

static uint64_t decode(const struct reader *r, const uint8_t *p, int bytes)
{
    uint64_t v = 0;
    for (int n = 0; n < bytes; n++)
        v = v << 8 | p[r->big_endian ? n : bytes - 1 - n];
    return v;
}

// The bytes must be inside the file.
static void read_bytes(struct reader *r, uint64_t pos, uint8_t *dst, int bytes)
{
    if (!r->src->read(r->src->user, pos, dst, bytes)) {
        memset(dst, 0, bytes);
        r->failed = true;
    }
}

static uint64_t get(struct reader *r, uint64_t pos, int bytes)
{
    uint8_t data[8];
    read_bytes(r, pos, data, bytes);
    return decode(r, data, bytes);
}

static uint64_t value(struct reader *r, const struct field *f, uint64_t n)
{
    return get(r, f->pos + n * f->bytes, f->bytes);
}

// The first value, or missing if there is none. False if it is too large.
static bool get_single(struct reader *r, const struct field *f,
                       int missing, int *out)
{
    uint64_t v = f->count ? value(r, f, 0) : (uint64_t)missing;
    *out = (int)(v & 0xffff);
    return v <= 0xffff;
}

// The value of all channels. Returns 0 if they differ.
static int get_common(struct reader *r, const struct field *f)
{
    // 1 is what counts without the tag, for both tags that this is for.
    uint64_t first = f->count ? value(r, f, 0) : 1;
    for (uint64_t n = 1; n < f->count; n++) {
        if (value(r, f, n) != first)
            return 0;
    }
    return first <= 0xffff ? (int)first : 0;
}

// Finds the values of tag n. entry is what follows the number of the tag, up to
// the values, which are at pos. wide is the size of positions and counts.
static bool find_values(struct reader *r, int n, const uint8_t *entry,
                        uint64_t pos, int wide, struct field *f)
{
    // BYTE, SHORT, LONG, LONG8, and UNDEFINED for a profile
    int type = (int)decode(r, entry, 2);
    int bytes = type == 1 ? 1 : type == 3 ? 2 : type == 4 ? 4 :
                type == 16 && wide == 8 ? 8 :
                type == 7 && n == PROFILE ? 1 : 0;
    uint64_t count = decode(r, entry + 2, wide);
    if (!bytes || !count || count > r->src->size / bytes)
        return false;
    // All of these are read one by one.
    if ((n == BITS || n == EXTRA || n == FORMAT) && count > MAX_COUNT)
        return false;
    // Few values are in the entry itself.
    if (count * bytes > (uint64_t)wide)
        pos = decode(r, entry + 2 + wide, wide);
    if (!inside(r, pos, count * bytes))
        return false;
    f->pos = pos;
    f->count = count;
    f->bytes = bytes;
    return true;
}

// Looks up all tags needed here. Others can contain anything.
static bool find_fields(struct reader *r, struct field *fields)
{
    // BigTIFF has 64 bits for positions, counts and values.
    if (!inside(r, 0, 8))
        return false;
    uint64_t version = get(r, 2, 2);
    if (version != 42 && version != 43)
        return false;
    bool big = version == 43, ok = true;
    int wide = big ? 8 : 4, count_bytes = big ? 8 : 2;
    int entry_bytes = 4 + 2 * wide;
    if (big && (!inside(r, 0, 16) || get(r, 4, 2) != 8 || get(r, 6, 2) != 0))
        return false;

    uint64_t pos = get(r, big ? 8 : 4, wide);
    if (!inside(r, pos, count_bytes))
        return false;
    uint64_t entries = get(r, pos, count_bytes);
    pos += count_bytes;
    if (entries > MAX_COUNT || !inside(r, pos, entries * entry_bytes))
        return false;

    for (; entries-- > 0; pos += entry_bytes) {
        uint8_t entry[20];
        read_bytes(r, pos, entry, entry_bytes);
        int tag = (int)decode(r, entry, 2), n = 0;
        while (n < FIELD_COUNT && tags[n] != tag)
            n++;
        if (n == FIELD_COUNT)
            continue;
        struct field *f = &fields[n];
        if (n == EXTRA && !f->seen && !decode(r, entry + 4, wide))
            continue; // the same as without the tag
        // Programs disagree about which one counts if there are two.
        if (f->seen || !find_values(r, n, entry + 2, pos + 4 + wide, wide, f)) {
            f->count = 0;
            // Go on, because the optional ones can still follow.
            ok &= n >= FIRST_OPTIONAL;
        }
        f->seen = true;
    }
    r->searched = !r->failed;
    return ok;
}

static void read_optional(struct reader *r, const struct field *fields,
                          struct tiff_info *info)
{
    const struct field *icc = &fields[PROFILE];
    int v;
    info->predictor = get_single(r, &fields[PREDICTOR], 1, &v) && v > 1;
    info->tiled = get_single(r, &fields[TILE_WIDTH], 0, &v) && v > 0;
    if (icc->count && icc->bytes == 1 && icc->count <= UINT32_MAX) {
        info->icc_pos = icc->pos;
        info->icc_size = (uint32_t)icc->count;
    }
    info->no_icc = r->searched && !icc->seen;
}

bool tiff_info_read(const struct source *src, struct tiff_info *info)
{
    struct reader r = {.src = src};
    struct field fields[FIELD_COUNT] = {0};
    uint8_t order[2];
    *info = (struct tiff_info){0};
    if (!inside(&r, 0, 2))
        return false;
    read_bytes(&r, 0, order, 2);
    if (memcmp(order, "II", 2) && memcmp(order, "MM", 2))
        return false;
    r.big_endian = order[0] == 'M';
    bool ok = find_fields(&r, fields);
    read_optional(&r, fields, info);
    if (!ok || !fields[WIDTH].count ||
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

    for (uint64_t n = 0; n < fields[EXTRA].count; n++) {
        uint64_t extra = value(&r, &fields[EXTRA], n);
        bool alpha = extra == 1 || extra == 2;
        info->has_alpha |= alpha;
        info->alpha_first |= alpha && n == 0;
    }

    // All red values, then all green and blue ones. Other images can have one
    // too, which means nothing.
    const struct field *map = &fields[COLOR_MAP];
    if (info->photometric == 3 && map->count) {
        uint64_t colors = map->count / 3;
        if (map->bytes != 2 || map->count % 3 || colors > 256)
            return false;
        info->colors = (int)colors;
        for (uint64_t n = 0; n < map->count; n++) {
            info->palette[n / colors][n % colors] =
                (uint16_t)value(&r, map, n);
        }
    }
    return !r.failed;
}
