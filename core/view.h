#pragma once

#define ZOOM_STEPS 4 // per doubling
#define ZOOM_MIN (1 / 256.0)
#define ZOOM_MAX 256.0

enum fit {
    FIT_NONE,
    FIT_SHRINK, // only if larger than the window
    FIT_WINDOW,
};

// Where the image is in the window, in window pixels.
struct view {
    double zoom;
    double x, y; // top left corner of the image
    enum fit fit; // follow the window size
};

// Centers the image. fit must not be FIT_NONE, and no size can be 0.
void view_fit(struct view *v, enum fit fit, int win_w, int win_h, int img_w,
              int img_h);
// The image stays in place at window position x/y.
void view_set_zoom(struct view *v, double zoom, double x, double y);
// Zooms in by steps, or out if negative, keeping x/y in place.
void view_step(struct view *v, int steps, double x, double y);
// For a new window size, which can be 0. img_w and img_h are 0 without an
// image. With FIT_NONE, don't call it without an old size, because the image
// would jump.
void view_resize(struct view *v, int old_w, int old_h, int win_w, int win_h,
                 int img_w, int img_h);
// The window pixel where the image is drawn from.
void view_origin(const struct view *v, int *x, int *y);
// The image pixel at a window pixel, which can be outside of the image.
void view_pixel(const struct view *v, int x, int y, int *px, int *py);
