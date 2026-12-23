#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exr.h"

#include "image.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static const struct {
    const char *ext;
    enum image_format format;
} exts[] = {
    {".png", FORMAT_SYSTEM}, {".jpg", FORMAT_SYSTEM}, {".jpeg", FORMAT_SYSTEM},
    {".bmp", FORMAT_SYSTEM}, {".gif", FORMAT_SYSTEM}, {".tif", FORMAT_SYSTEM},
    {".tiff", FORMAT_SYSTEM},
    {".tga", FORMAT_TGA}, {".hdr", FORMAT_HDR}, {".exr", FORMAT_EXR},
};

static const size_t pixel_sizes[] = {
    [DEPTH_U8] = 4, [DEPTH_U16] = 8, [DEPTH_F16] = 8, [DEPTH_F32] = 16,
};

struct image *image_alloc(int w, int h, enum image_depth depth)
{
    struct image *img = malloc(sizeof(*img));
    if (!img)
        return NULL;
    *img = (struct image){.w = w, .h = h, .depth = depth};
    img->pixels = malloc((size_t)w * h * pixel_sizes[depth]);
    if (!img->pixels) {
        free(img);
        return NULL;
    }
    return img;
}

void image_free(struct image *img)
{
    if (img)
        free(img->pixels);
    free(img);
}

// b is in lower case. Only for ASCII, and the same for every language.
static bool equal_ignore_case(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        if ((*a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a) != *b)
            return false;
    }
    return *a == *b;
}

enum image_format image_format(const char *path)
{
    // A dot in a folder name is no problem, because no extension has a slash.
    const char *ext = strrchr(path, '.');
    for (size_t n = 0; ext && n < COUNT(exts); n++) {
        if (equal_ignore_case(ext, exts[n].ext))
            return exts[n].format;
    }
    return FORMAT_NONE;
}

size_t image_pixel_size(const struct image *img)
{
    return pixel_sizes[img->depth];
}

bool image_is_float(const struct image *img)
{
    return img->depth == DEPTH_F16 || img->depth == DEPTH_F32;
}

void image_get_pixel(const struct image *img, int x, int y, int i[4],
                     float f[4])
{
    const char *p = (const char *)img->pixels +
                    ((size_t)y * img->w + x) * image_pixel_size(img);

    if (img->depth == DEPTH_F16) {
        exr_half_to_float((const uint16_t *)p, f, 4);
    } else if (img->depth == DEPTH_F32) {
        memcpy(f, p, 4 * sizeof(float));
    }

    for (int c = 0; c < 4; c++) {
        if (img->depth == DEPTH_U8) {
            i[c] = ((const uint8_t *)p)[c];
            f[c] = i[c] / 255.0f;
        } else if (img->depth == DEPTH_U16) {
            i[c] = ((const uint16_t *)p)[c];
            f[c] = i[c] / 65535.0f;
        } else {
            // fmaxf() also turns NaN into 0.
            i[c] = (int)(fminf(fmaxf(f[c], 0), 1) * 255 + 0.5f);
        }
    }
}

bool image_check_size(int64_t w, int64_t h, char *err, size_t err_len)
{
    if (w < 1 || h < 1) {
        snprintf(err, err_len, "image is empty");
        return false;
    }
    if (w > IMAGE_MAX_SIZE || h > IMAGE_MAX_SIZE) {
        snprintf(err, err_len, "%lldx%lld is too large, the limit is %dx%d",
                 w, h, IMAGE_MAX_SIZE, IMAGE_MAX_SIZE);
        return false;
    }
    return true;
}

struct image *image_orient(struct image *img, int orientation)
{
    bool swap = orientation >= 5;
    struct image *out = image_alloc(swap ? img->h : img->w,
                                    swap ? img->w : img->h, img->depth);
    if (!out) {
        image_free(img);
        return NULL;
    }

    bool flip_x = orientation == 2 || orientation == 3 ||
                  orientation == 7 || orientation == 8;
    bool flip_y = orientation == 3 || orientation == 4 ||
                  orientation == 6 || orientation == 7;
    size_t size = image_pixel_size(img);
    char *dst = out->pixels;

    for (int y = 0; y < out->h; y++) {
        for (int x = 0; x < out->w; x++) {
            // Position in the source image, before mirroring.
            int sx = swap ? y : x;
            int sy = swap ? x : y;
            if (flip_x)
                sx = img->w - 1 - sx;
            if (flip_y)
                sy = img->h - 1 - sy;
            memcpy(dst, (char *)img->pixels +
                        ((size_t)sy * img->w + sx) * size, size);
            dst += size;
        }
    }

    image_free(img);
    return out;
}
