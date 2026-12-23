#pragma once

#include <stdbool.h>
#include <wchar.h>

#include <d3d11.h>
#include <windows.h>

#include "histogram.h"
#include "image.h"

// Everything visible in the window. Positions are in window pixels.
struct frame {
    // Position and scale of the image set with render_set_image().
    bool show_image;
    int x, y;
    double zoom;
    int channel; // 0: RGB, 1-4: only R, G, B or A

    // Text in the corners, can be empty.
    const wchar_t *label;
    const wchar_t *info;

    // Shows the last render_set_histogram().
    bool histogram;
    const wchar_t *hist_text;

    // Magnifier around image pixel px/py, next to the cursor at cx/cy. This
    // also draws the cursor itself, because the system cursor is always ahead
    // of what the program draws, and the magnifier would lag behind it.
    bool magnifier;
    int px, py;
    int cx, cy;
    const wchar_t *values;
};

struct render;

// Returns NULL if Direct3D is not available.
struct render *render_create(HWND hwnd);
ID3D11Device *render_device(struct render *r);
void render_resize(struct render *r, int w, int h);
void render_set_dpi(struct render *r, int dpi);

// Copy an image to the GPU. Can be called from any thread. Returns NULL for
// images too large to be worth holding twice, and on errors.
ID3D11Texture2D *render_upload(ID3D11Device *dev, const struct image *img);

// tex is the result of render_upload(). Returns false if out of video memory.
bool render_set_image(struct render *r, const struct image *img,
                      ID3D11Texture2D *tex);

void render_set_histogram(struct render *r, const struct histogram *hist);

void render_draw(struct render *r, const struct frame *f);
// Returns false if the GPU was lost.
bool render_present(struct render *r);
