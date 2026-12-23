#include <string.h>

#include "bytes.h"
#include "chunks.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))

// The search reads at most this many blocks. Real files have a few hundred
// chunks or segments before the pixels at most, and need up to two blocks for
// each. Damaged ones could have millions, or gigabytes of nothing.
#define MAX_BLOCKS 4096
#define DATA_SIZE 14

bool source_read(const struct source *src, uint64_t pos, void *dst, size_t len)
{
    return pos <= src->size && len <= src->size - pos &&
           src->read(src->user, pos, dst, len);
}

// len bytes at pos, valid until the next call. NULL if they are behind the end
// of the file or can't be read, or if there were too many blocks. Reads whole
// blocks, without a call to the app for each small piece.
static const uint8_t *peek(struct chunks *c, uint64_t pos, size_t len)
{
    if (pos >= c->block_pos && pos - c->block_pos <= c->block_len &&
        len <= c->block_len - (size_t)(pos - c->block_pos))
        return c->block + (pos - c->block_pos);
    uint64_t size = c->src->size;
    if (pos > size || len > size - pos || c->count == MAX_BLOCKS)
        return NULL;
    c->count++;
    c->block_pos = pos;
    c->block_len = (size_t)MIN(size - pos, sizeof(c->block));
    if (!source_read(c->src, pos, c->block, c->block_len)) {
        c->block_len = 0;
        return NULL;
    }
    return c->block;
}

// Returns false if the file doesn't start with these bytes.
static bool start(struct chunks *c, const char *bytes, size_t len)
{
    if (c->next)
        return true;
    const uint8_t *p = peek(c, 0, len);
    if (!p || memcmp(p, bytes, len))
        return false;
    c->next = len;
    return true;
}

bool png_next(struct chunks *c, struct chunk *chunk)
{
    if (c->complete || !start(c, "\x89PNG\r\n\x1a\n", 8))
        return false;
    const uint8_t *p = peek(c, c->next, 8);
    if (!p)
        return false;
    if (!memcmp(p + 4, "IDAT", 4) || !memcmp(p + 4, "IEND", 4)) {
        c->complete = true;
        return false;
    }
    uint32_t len = be32(p);
    p = peek(c, c->next, 8 + MIN(len, DATA_SIZE));
    if (!p)
        return false;
    *chunk = (struct chunk){.pos = c->next + 8, .len = len, .data = p + 8};
    memcpy(chunk->type, p + 4, 4);
    chunk->is_profile = !memcmp(chunk->type, "iCCP", 4);
    c->next += 12ull + len;
    return true;
}

bool jpeg_next(struct chunks *c, struct chunk *chunk)
{
    static const char icc[] = "ICC_PROFILE"; // the 0 is a part of it
    if (c->complete || !start(c, "\xff\xd8", 2))
        return false;
    const uint8_t *p;
    while ((p = peek(c, c->next, 2))) {
        int marker = p[1];
        // Decoders skip fill bytes, and anything else between segments.
        if (p[0] != 0xff || marker == 0xff || marker == 0) {
            c->next++;
            continue;
        }
        // Markers without a length.
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
            c->next += 2;
            continue;
        }
        // The pixels or the end of the image.
        if (marker == 0xda || marker == 0xd9) {
            c->complete = true;
            return false;
        }
        p = peek(c, c->next, 4);
        uint32_t len = p ? be16(p + 2) : 0;
        if (len < 2)
            return false;
        len -= 2;
        p = peek(c, c->next + 4, MIN(len, DATA_SIZE));
        if (!p)
            return false;
        *chunk = (struct chunk){
            .marker = marker, .pos = c->next + 4, .len = len, .data = p,
            .is_profile = marker == 0xe2 && len >= sizeof(icc) &&
                          !memcmp(p, icc, sizeof(icc)),
        };
        c->next += 4ull + len;
        return true;
    }
    return false;
}
