#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "panel.h"

#define MAG_CELL 10 // size of a magnified pixel
#define HIST_H 128

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

// printf() writes NaN differently on each system.
struct number {
    char str[32];
};

static struct number number(float v, int digits)
{
    struct number n = {"nan"};
    if (!isnan(v))
        snprintf(n.str, sizeof(n.str), "%.*g", digits, v);
    return n;
}

#define NUM(v, digits) number(v, digits).str

// Adds to the string in buf, and cuts off what doesn't fit.
__attribute__((format(printf, 3, 4)))
static void append(char *buf, size_t len, const char *fmt, ...)
{
    size_t pos = strlen(buf);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + pos, len - pos, fmt, ap);
    va_end(ap);
}

void cursor_rects(int dpi, struct rect rects[CURSOR_RECTS])
{
    int half = ((2 * dpi / 96 - 1) | 1) / 2; // the width is always odd
    int start = 4 * dpi / 96, end = 10 * dpi / 96;

    rects[0] = (struct rect){-half, -half, half + 1, half + 1};
    rects[1] = (struct rect){-half, -end, half + 1, -start + 1};
    rects[2] = (struct rect){-half, start, half + 1, end + 1};
    rects[3] = (struct rect){-end, -half, -start + 1, half + 1};
    rects[4] = (struct rect){start, -half, end + 1, half + 1};
}

static struct rect rect_at(int x, int y, int w, int h)
{
    return (struct rect){x, y, x + w, y + h};
}

void magnifier_layout(struct magnifier *m, int dpi, int win_w, int win_h,
                      int cx, int cy, int text_w, int text_h)
{
    int cell = MAG_CELL * dpi / 96;
    int size = cell * MAG_PIXELS;
    int gap = 16 * dpi / 96;
    int line = MAX(dpi / 96, 1);
    int w = MAX(size, text_w) + line * 2, h = size + text_h + line * 2;

    // Below and right of the cursor, or on the other side if there's no space.
    int x = cx + gap, y = cy + gap;
    if (x + w > win_w)
        x = cx - gap - w;
    if (y + h > win_h)
        y = cy - gap - h;
    x = MAX(MIN(x, win_w - w), 0);
    y = MAX(MIN(y, win_h - h), 0);

    // The border is what's left of the lighter rectangle.
    m->back[0] = (struct shape){rect_at(x, y, w, h), 0.6f, 1};
    m->back[1] = (struct shape){
        rect_at(x + line, y + line, w - line * 2, h - line * 2), 0.12f, 1,
    };
    m->text = rect_at(x + line, y + line + size, text_w, text_h);
    x += (w - size) / 2;
    y += line;
    m->pixels = rect_at(x, y, size, size);

    // Lines on both sides of the center row and column. Each is dark with a
    // light edge, to be visible on any image.
    int a = MAG_PIXELS / 2 * cell, b = a + cell;
    int pos[4][2] = {{a - line, 0}, {b, 0}, {a - line * 2, 1}, {b + line, 1}};
    struct shape *front = m->front;
    for (int n = 0; n < 4; n++) {
        float gray = (float)pos[n][1], alpha = gray ? 0.25f : 0.7f;
        *front++ = (struct shape){
            rect_at(x + pos[n][0], y, line, size), gray, alpha,
        };
        *front++ = (struct shape){
            rect_at(x, y + pos[n][0], size, line), gray, alpha,
        };
    }

    struct rect rects[CURSOR_RECTS];
    cursor_rects(dpi, rects);
    for (int n = 0; n < CURSOR_RECTS; n++) {
        struct rect r = {
            rects[n].left + cx, rects[n].top + cy,
            rects[n].right + cx, rects[n].bottom + cy,
        };
        struct rect edge = {r.left - 1, r.top - 1, r.right + 1, r.bottom + 1};
        *front++ = (struct shape){edge, 0, 1};
        *front++ = (struct shape){r, 1, 1};
    }
}

void magnifier_text(char *buf, size_t len, const struct image *img, int px,
                    int py)
{
    char pos[32];
    // Pad everything, so that the size of the magnifier never changes.
    snprintf(pos, sizeof(pos), "X %d  Y %d", px, py);
    snprintf(buf, len, "%-21s", pos);
    if (px < 0 || py < 0 || px >= img->w || py >= img->h) {
        append(buf, len, "\nR\nG\nB\nA");
        return;
    }
    int i[4];
    float f[4];
    image_get_pixel(img, px, py, i, f);
    for (int c = 0; c < 4; c++) {
        append(buf, len, "\n%c %5d  %-12s", "RGBA"[c], i[c], NUM(f[c], 6));
    }
}

void histogram_text(char *buf, size_t len, const struct image *img,
                    const struct histogram *hist)
{
    double total = (double)img->w * img->h;
    snprintf(buf, len, "        min       max");
    if (image_is_float(img))
        append(buf, len, "      <0      >1");
    for (int c = 0; c < 4; c++) {
        // Nothing but NaN.
        bool empty = hist->min[c] > hist->max[c];
        append(buf, len, "\n%c %9s %9s", "RGBA"[c],
               NUM(empty ? NAN : hist->min[c], 4),
               NUM(empty ? NAN : hist->max[c], 4));
        if (image_is_float(img)) {
            append(buf, len, " %6.2f%% %6.2f%%", hist->below[c] * 100 / total,
                   hist->above[c] * 100 / total);
        }
    }
}

void histogram_heights(const struct histogram *hist,
                       float heights[HIST_BINS][4])
{
    // Often most of the image is black or white, which would make everything
    // else too small to see. So the ends don't count, and get cut off.
    uint32_t peaks[4] = {0};
    for (int c = 0; c < 4; c++) {
        for (int n = 1; n < HIST_BINS - 1; n++)
            peaks[c] = MAX(peaks[c], hist->bins[c][n]);
    }
    uint32_t rgb = MAX(peaks[0], MAX(peaks[1], peaks[2]));

    for (int c = 0; c < 4; c++) {
        uint32_t peak = MAX(c < 3 ? rgb : peaks[c], 1);
        for (int n = 0; n < HIST_BINS; n++) {
            // Bins that aren't empty are always visible.
            uint32_t count = hist->bins[c][n];
            float h = MIN((float)count / peak, 1);
            heights[n][c] = count ? MAX(h, 0.01f) : 0;
        }
    }
}

struct rect histogram_rect(int dpi, int win_h)
{
    // Every bin has the same width in pixels.
    int w = HIST_BINS * MAX((dpi + 48) / 96, 1);
    int h = HIST_H * dpi / 96;
    return rect_at(0, win_h - h, w, h);
}
