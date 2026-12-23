#pragma once

#include <stdint.h>

#include "image.h"

#define HIST_BINS 256

// Distribution of the stored values from 0 to 1, for each of R, G, B and A.
// NaN is not counted at all.
struct histogram {
    uint32_t bins[4][HIST_BINS];
    uint32_t below[4], above[4]; // less than 0, more than 1
    float min[4], max[4];
};

// Looks at every pixel, using all CPU cores. Returns false if out of memory.
bool histogram_compute(struct histogram *hist, const struct image *img);
