#include <math.h>

#include "view.h"

void view_fit(struct view *v, enum fit fit, int win_w, int win_h, int img_w,
              int img_h)
{
    v->fit = fit;
    v->zoom = fmin((double)win_w / img_w, (double)win_h / img_h);
    if (fit == FIT_SHRINK)
        v->zoom = fmin(v->zoom, 1);
    v->x = (win_w - img_w * v->zoom) / 2;
    v->y = (win_h - img_h * v->zoom) / 2;
}

void view_set_zoom(struct view *v, double zoom, double x, double y)
{
    v->x = x - (x - v->x) * zoom / v->zoom;
    v->y = y - (y - v->y) * zoom / v->zoom;
    v->zoom = zoom;
    v->fit = FIT_NONE;
}

// Goes to the next power of 2^(1/ZOOM_STEPS), which always includes 100%.
void view_step(struct view *v, int steps, double x, double y)
{
    if (!steps)
        return;
    double level = log2(v->zoom) * ZOOM_STEPS;
    level = steps > 0 ? floor(level + 1e-6) : ceil(level - 1e-6);
    double zoom = exp2((level + steps) / ZOOM_STEPS);
    view_set_zoom(v, fmin(fmax(zoom, ZOOM_MIN), ZOOM_MAX), x, y);
}

void view_resize(struct view *v, int old_w, int old_h, int win_w, int win_h,
                 int img_w, int img_h)
{
    if (!v->fit) {
        v->x += (win_w - old_w) / 2.0;
        v->y += (win_h - old_h) / 2.0;
    } else if (img_w) {
        view_fit(v, v->fit, win_w > 1 ? win_w : 1, win_h > 1 ? win_h : 1,
                 img_w, img_h);
    }
}

// Whole pixels, so that 100% is exact.
void view_origin(const struct view *v, int *x, int *y)
{
    *x = (int)floor(v->x + 0.5);
    *y = (int)floor(v->y + 0.5);
}

void view_pixel(const struct view *v, int x, int y, int *px, int *py)
{
    int left, top;
    view_origin(v, &left, &top);
    *px = (int)floor((x + 0.5 - left) / v->zoom);
    *py = (int)floor((y + 0.5 - top) / v->zoom);
}
