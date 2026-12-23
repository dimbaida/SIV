#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

enum image_format {
    FORMAT_NONE,   // not supported
    FORMAT_SYSTEM, // for a decoder of the operating system
    FORMAT_EXR,
    FORMAT_HDR,
    FORMAT_TGA,
};

// Goes by the extension, in upper or lower case.
enum image_format image_format(const char *path);

// The pixels are not initialized. Returns NULL if out of memory.
struct image *image_alloc(int w, int h, enum image_depth depth);
void image_free(struct image *img);

size_t image_pixel_size(const struct image *img);
bool image_is_float(const struct image *img);

// Integer and float value of every channel. x and y must be inside the image.
void image_get_pixel(const struct image *img, int x, int y, int i[4],
                     float f[4]);

// If the size is not supported, returns false and writes the reason to err.
bool image_check_size(int64_t w, int64_t h, char *err, size_t err_len);

// Apply an EXIF orientation (2-8). Consumes img. Returns NULL if out of memory.
struct image *image_orient(struct image *img, int orientation);
