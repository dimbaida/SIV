#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

// Limit of a Direct3D 11 texture.
#define IMAGE_MAX_SIZE 16384

enum image_depth {
    DEPTH_U8,
    DEPTH_U16,
    DEPTH_F16,
    DEPTH_F32,
};

// Interleaved RGBA, rows top to bottom without padding.
struct image {
    int w, h;
    enum image_depth depth;
    void *pixels;
};

// Can be called from any thread that has COM initialized. On failure, returns
// NULL and writes the reason to err.
struct image *image_load(const wchar_t *path, wchar_t *err, size_t err_len);
void image_free(struct image *img);

bool image_supported_ext(const wchar_t *path);

size_t image_pixel_size(const struct image *img);
bool image_is_float(const struct image *img);

// Integer and float value of every channel. x and y must be inside the image.
void image_get_pixel(const struct image *img, int x, int y, int i[4],
                     float f[4]);
