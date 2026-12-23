#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "bytes.h"
#include "profile.h"
#include "tiff_info.h"

// Of a profile, also before it is unpacked. Real ones have a few MB at most.
#define MAX_SIZE (16 << 20)
// Chunks or segments before the pixels. Damaged files could have millions.
#define MAX_CHUNKS 4096

static bool read_at(const struct source *src, uint64_t pos, void *dst,
                    size_t len)
{
    return pos <= src->size && len <= src->size - pos &&
           src->read(src->user, pos, dst, len);
}

static void *read_block(const struct source *src, uint64_t pos, size_t len)
{
    if (!len || len > MAX_SIZE || pos > src->size || len > src->size - pos)
        return NULL;
    void *data = malloc(len);
    if (data && !read_at(src, pos, data, len)) {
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
    uint8_t head[8];
    uint64_t pos = 8;
    for (int n = 0; n < MAX_CHUNKS && read_at(src, pos, head, 8); n++) {
        uint32_t len = be32(head);
        if (!memcmp(head + 4, "IDAT", 4))
            return NULL;
        if (!memcmp(head + 4, "iCCP", 4)) {
            uint8_t *data = read_block(src, pos + 8, len);
            void *profile = data ? unpack_iccp(data, len, size) : NULL;
            free(data);
            return profile;
        }
        pos += 12ull + len;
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
        if (!read_at(src, parts[n].pos, data + done, parts[n].len)) {
            free(data);
            return NULL;
        }
        done += parts[n].len;
    }
    *size = total;
    return data;
}

// Goes through the segments like read_jpeg() in core/describe.c.
static void *read_jpeg(const struct source *src, size_t *size)
{
    struct part parts[256] = {0};
    int count = 0;
    uint8_t head[4], name[14];
    uint64_t pos = 2;
    for (int n = 0; n < MAX_CHUNKS && read_at(src, pos, head, 4); n++) {
        int marker = head[1];
        if (head[0] != 0xff || marker == 0xff || marker == 0) {
            pos++;
            continue;
        }
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
            pos += 2;
            continue;
        }
        uint32_t len = be16(head + 2);
        if (marker == 0xda || marker == 0xd9 || len < 2)
            break;
        if (marker == 0xe2 && len >= 2 + sizeof(name) &&
            read_at(src, pos + 4, name, sizeof(name)) &&
            !memcmp(name, "ICC_PROFILE", 12))
        {
            // The number of this part and how many there are.
            int part = name[12];
            if (!part || part > name[13] || parts[part].pos ||
                (count && name[13] != count))
                return NULL;
            count = name[13];
            parts[part] = (struct part){
                pos + 4 + sizeof(name), len - 2 - (uint32_t)sizeof(name),
            };
        }
        pos += 2 + len;
    }
    return join_parts(src, parts, count, size);
}

void *profile_read(const struct source *src, size_t *size)
{
    uint8_t head[8];
    struct tiff_info info;
    *size = 0;
    if (!read_at(src, 0, head, sizeof(head)))
        return NULL;
    if (!memcmp(head, "\x89PNG\r\n\x1a\n", 8))
        return read_png(src, size);
    if (!memcmp(head, "\xff\xd8", 2))
        return read_jpeg(src, size);
    // Its other values don't matter here.
    tiff_info_read(src, &info);
    void *data = read_block(src, info.icc_pos, info.icc_size);
    if (data)
        *size = info.icc_size;
    return data;
}
