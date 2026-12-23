#pragma once

#include <stddef.h>

#include "histogram.h"
#include "image.h"

// The magnifier and the histogram: their text, layout and scaling. Sizes are
// for 96 DPI, and dpi scales them.

struct rect {
    int left, top, right, bottom; // right and bottom are outside
};

// A cross with a gap, around position 0/0, without its black edge of 1 pixel.
#define CURSOR_RECTS 5
void cursor_rects(int dpi, struct rect rects[CURSOR_RECTS]);

#define MAG_PIXELS 15 // odd, so that there is one in the center

struct shape {
    struct rect rect;
    float gray, alpha; // not premultiplied
};

// Everything in window pixels, to be drawn in this order.
struct magnifier {
    struct shape back[2];
    struct rect text;
    struct rect pixels; // MAG_PIXELS in each direction
    struct shape front[8 + 2 * CURSOR_RECTS]; // lines, then the cursor
};

// For the cursor at cx/cy. text_w and text_h are the size of the drawn values.
void magnifier_layout(struct magnifier *m, int dpi, int win_w, int win_h,
                      int cx, int cy, int text_w, int text_h);
// px/py can be outside of the image. The text always has the same size.
void magnifier_text(char *buf, size_t len, const struct image *img, int px,
                    int py);

void histogram_text(char *buf, size_t len, const struct image *img,
                    const struct histogram *hist);
// From 0 to 1, for each bin and channel.
void histogram_heights(const struct histogram *hist,
                       float heights[HIST_BINS][4]);
// The bars, in the bottom left corner. The text is directly above.
struct rect histogram_rect(int dpi, int win_h);
