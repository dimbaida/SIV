#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "describe.h"

// How the first image of a TIFF is stored, as far as ImageIO doesn't tell.
struct tiff_info {
    uint32_t w, h;
    int bits;          // of one value, 0 if they differ
    int samples;       // values of one pixel
    int compression;   // 1: none, 7: JPG, ...
    int photometric;   // 0: 0 is white, 1: gray, 2: RGB, 3: palette, ...
    int sample_format; // 1: unsigned, 2: signed, 3: float, 0 if they differ
    bool separate;     // each channel in a plane of its own
    bool has_alpha;    // a value is marked as alpha
    bool alpha_first;  // the first one after the colors is
    int colors;        // in the palette, 0 if photometric isn't 3
    uint16_t palette[3][256];

    // Only for the file information. False or 0 if missing or damaged. Also
    // valid if tiff_info_read() returns false.
    bool predictor, tiled;
    uint64_t icc_pos;
    uint32_t icc_size;
    bool no_icc;       // there is none, not even a damaged one
};

// Reads the first directory of a TIFF or BigTIFF, but no pixels. Returns false
// if anything needed for info is damaged or unusual.
bool tiff_info_read(const struct source *src, struct tiff_info *info);
