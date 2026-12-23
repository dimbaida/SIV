#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "chunks.h"
#include "profile.h"
#include "tiff_info.h"

// Of a profile, also before it is unpacked. Real ones have a few MB at most.
#define MAX_SIZE (16 << 20)

static void *read_block(const struct source *src, uint64_t pos, size_t len)
{
    if (!len || len > MAX_SIZE || pos > src->size || len > src->size - pos)
        return NULL;
    void *data = malloc(len);
    if (data && !source_read(src, pos, data, len)) {
        free(data);
        data = NULL;
    }
    return data;
}

// A name that ends with 0, a 0 for the method, then the packed profile.
static void *unpack_iccp(const uint8_t *data, size_t len, size_t *size)
{
    const uint8_t *end = memchr(data, 0, len);
    size_t start = end ? end - data + 2 : len;
    if (start >= len || end[1])
        return NULL;
    uLongf unpacked = MAX_SIZE;
    uint8_t *profile = malloc(unpacked);
    // Also fails if there isn't enough room.
    if (!profile || uncompress(profile, &unpacked, data + start,
                               len - start) != Z_OK || !unpacked) {
        free(profile);
        return NULL;
    }
    *size = unpacked;
    void *smaller = realloc(profile, unpacked);
    return smaller ? smaller : profile;
}

static void *read_png(const struct source *src, size_t *size)
{
    struct chunks c = {.src = src};
    struct chunk chunk;
    while (png_next(&c, &chunk)) {
        if (chunk.is_profile) {
            uint8_t *data = read_block(src, chunk.pos, chunk.len);
            void *profile = data ? unpack_iccp(data, chunk.len, size) : NULL;
            free(data);
            return profile;
        }
    }
    return NULL;
}

struct part {
    uint64_t pos; // 0 if missing
    uint32_t len;
};

// parts[0] is unused, because the numbers start at 1.
static void *join_parts(const struct source *src, const struct part *parts,
                        int count, size_t *size)
{
    size_t total = 0, done = 0;
    for (int n = 1; n <= count; n++) {
        if (!parts[n].pos)
            return NULL;
        total += parts[n].len;
    }
    uint8_t *data = total && total <= MAX_SIZE ? malloc(total) : NULL;
    if (!data)
        return NULL;
    for (int n = 1; n <= count; n++) {
        if (!source_read(src, parts[n].pos, data + done, parts[n].len)) {
            free(data);
            return NULL;
        }
        done += parts[n].len;
    }
    *size = total;
    return data;
}

static void *read_jpeg(const struct source *src, size_t *size)
{
    // The name, the number of this part and how many there are.
    enum { NAME = 12, HEADER = NAME + 2 };
    struct chunks c = {.src = src};
    struct chunk chunk;
    struct part parts[256] = {0};
    int count = 0;
    while (jpeg_next(&c, &chunk)) {
        // A part has at least its number and how many there are.
        if (!chunk.is_profile || chunk.len < HEADER)
            continue;
        int part = chunk.data[NAME], total = chunk.data[NAME + 1];
        if (!part || part > total || parts[part].pos ||
            (count && total != count))
            return NULL;
        count = total;
        parts[part] = (struct part){chunk.pos + HEADER, chunk.len - HEADER};
    }
    return join_parts(src, parts, count, size);
}

static void *read_tiff(const struct source *src, size_t *size)
{
    struct tiff_info info;
    // Its other values don't matter here.
    tiff_info_read(src, &info);
    void *data = read_block(src, info.icc_pos, info.icc_size);
    if (data)
        *size = info.icc_size;
    return data;
}

void *profile_read(const struct source *src, size_t *size)
{
    *size = 0;
    // Each one only looks at the start if it is another format.
    void *profile = read_png(src, size);
    if (!profile)
        profile = read_jpeg(src, size);
    return profile ? profile : read_tiff(src, size);
}
