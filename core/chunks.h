#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "describe.h"

// Returns false if not all of len bytes are inside the file or can be read.
bool source_read(const struct source *src, uint64_t pos, void *dst,
                 size_t len);

// The search through what is before the pixels of a PNG or JPG. Starts as
// {.src = src}.
struct chunks {
    const struct source *src;
    bool complete; // the pixels or the end of the image were reached

    // Only for chunks.c.
    uint64_t next;
    uint64_t block_pos;
    size_t block_len;
    int count;
    uint8_t block[4096];
};

// A chunk of a PNG or a segment of a JPG.
struct chunk {
    char type[4];        // only in a PNG
    int marker;          // only in a JPG, the byte after 0xff
    bool is_profile;     // or a part of it, but it can be damaged
    uint64_t pos;        // of the data, which can end behind the file
    uint32_t len;
    const uint8_t *data; // the first 14 bytes, or len if that is less. Valid
                         // until the next call.
};

// Return false at the end of the search, or if the file is no PNG or JPG.
bool png_next(struct chunks *c, struct chunk *chunk);
bool jpeg_next(struct chunks *c, struct chunk *chunk);
