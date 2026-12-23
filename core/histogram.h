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

// What one thread has counted. Parts can be merged in any order.
struct hist_part;

// An image is counted in bands of rows, each exactly once, on any thread.
int hist_bands(const struct image *img);
// NULL if out of memory.
struct hist_part *hist_part_create(const struct image *img);
// band is from 0 to hist_bands() - 1.
void hist_part_count(struct hist_part *part, const struct image *img, int band);
void hist_part_merge(struct hist_part *dst, const struct hist_part *src);
// The histogram of everything that was counted in part.
void hist_part_finish(const struct hist_part *part, const struct image *img,
                      struct histogram *hist);
void hist_part_free(struct hist_part *part);
