#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "exr.h"

#include "histogram.h"

#define BAND_ROWS 64

#define MIN(a, b) ((a) < (b) ? (a) : (b))

struct hist_part {
    struct histogram hist; // of 32-bit floats, which are counted directly
    int codes; // number of possible values, 0 for 32-bit float
    uint32_t counts[]; // [codes][4]
};

// fminf() and fmaxf() may return either zero of -0 and 0, which would make the
// result depend on the order.
static float min_value(float a, float b)
{
    if (a == 0 && b == 0)
        return signbit(a) ? a : b;
    return fminf(a, b);
}

static float max_value(float a, float b)
{
    if (a == 0 && b == 0)
        return signbit(a) ? b : a;
    return fmaxf(a, b);
}

static void add_value(struct histogram *h, int c, float v, uint32_t count)
{
    if (isnan(v))
        return;
    h->min[c] = min_value(h->min[c], v);
    h->max[c] = max_value(h->max[c], v);
    if (v < 0)
        h->below[c] += count;
    else if (v > 1)
        h->above[c] += count;
    else
        h->bins[c][(int)(v * (HIST_BINS - 1) + 0.5f)] += count;
}

static void init(struct histogram *h)
{
    memset(h, 0, sizeof(*h));
    for (int c = 0; c < 4; c++) {
        h->min[c] = INFINITY;
        h->max[c] = -INFINITY;
    }
}

static void merge(struct histogram *dst, const struct histogram *src)
{
    for (int c = 0; c < 4; c++) {
        for (int n = 0; n < HIST_BINS; n++)
            dst->bins[c][n] += src->bins[c][n];
        dst->below[c] += src->below[c];
        dst->above[c] += src->above[c];
        dst->min[c] = min_value(dst->min[c], src->min[c]);
        dst->max[c] = max_value(dst->max[c], src->max[c]);
    }
}

int hist_bands(const struct image *img)
{
    return (img->h + BAND_ROWS - 1) / BAND_ROWS;
}

struct hist_part *hist_part_create(const struct image *img)
{
    int codes = img->depth == DEPTH_U8 ? 256 :
                img->depth == DEPTH_F32 ? 0 : 65536;
    struct hist_part *part =
        calloc(1, sizeof(*part) + (size_t)codes * 4 * sizeof(*part->counts));
    if (!part)
        return NULL;
    init(&part->hist);
    part->codes = codes;
    return part;
}

void hist_part_count(struct hist_part *part, const struct image *img, int band)
{
    uint32_t *counts = part->counts;
    int y = band * BAND_ROWS;
    size_t start = (size_t)y * img->w * 4;
    size_t end = (size_t)MIN(y + BAND_ROWS, img->h) * img->w * 4;

    if (img->depth == DEPTH_U8) {
        const uint8_t *p = img->pixels;
        for (size_t n = start; n < end; n++)
            counts[p[n] * 4 + (n & 3)]++;
    } else if (img->depth == DEPTH_F32) {
        const float *p = img->pixels;
        for (size_t n = start; n < end; n++)
            add_value(&part->hist, n & 3, p[n], 1);
    } else {
        const uint16_t *p = img->pixels;
        for (size_t n = start; n < end; n++)
            counts[p[n] * 4 + (n & 3)]++;
    }
}

void hist_part_merge(struct hist_part *dst, const struct hist_part *src)
{
    merge(&dst->hist, &src->hist);
    for (int n = 0; n < dst->codes * 4; n++)
        dst->counts[n] += src->counts[n];
}

void hist_part_finish(const struct hist_part *part, const struct image *img,
                      struct histogram *hist)
{
    *hist = part->hist;
    for (int n = 0; n < part->codes * 4; n++) {
        if (!part->counts[n])
            continue;
        float v;
        if (img->depth == DEPTH_F16) {
            uint16_t half = (uint16_t)(n / 4);
            exr_half_to_float(&half, &v, 1);
        } else {
            v = n / 4 / (float)(part->codes - 1);
        }
        add_value(hist, n & 3, v, part->counts[n]);
    }
}

void hist_part_free(struct hist_part *part)
{
    free(part);
}
