#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exr.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_TGA
#define STBI_ONLY_HDR
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "stb_image.h"
#pragma clang diagnostic pop

#include "decode.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static struct image *load_stb(const void *data, size_t size, bool hdr,
                              char *err, size_t err_len)
{
    int w, h, comp;
    if (size > INT_MAX) {
        snprintf(err, err_len, "file is too large");
        return NULL;
    }
    int len = (int)size;
    if (!stbi_info_from_memory(data, len, &w, &h, &comp))
        goto fail;
    if (!image_check_size(w, h, err, err_len))
        return NULL;

    void *pixels = hdr ? (void *)stbi_loadf_from_memory(data, len, &w, &h,
                                                        &comp, 4)
                       : stbi_load_from_memory(data, len, &w, &h, &comp, 4);
    if (!pixels)
        goto fail;

    struct image *img = malloc(sizeof(*img));
    if (!img) {
        free(pixels);
        snprintf(err, err_len, "out of memory");
        return NULL;
    }
    *img = (struct image){w, h, hdr ? DEPTH_F32 : DEPTH_U8, pixels};
    return img;

fail:
    snprintf(err, err_len, "%s", stbi_failure_reason());
    return NULL;
}

static int find_channel(const exr_header *hdr, const char *layer,
                        size_t layer_len, const char *name)
{
    for (int n = 0; n < hdr->num_channels; n++) {
        const char *s = hdr->channels[n].name;
        if (!strncmp(s, layer, layer_len) && !strcmp(s + layer_len, name))
            return n;
    }
    return -1;
}

// Find the main color layer: plain RGBA, or else the first "layer.R" etc.
// Unused entries of ch are set to -1. Returns false if there is no color.
static bool find_rgba(const exr_header *hdr, int ch[4])
{
    static const char *const names[4] = {"R", "G", "B", "A"};
    const char *layer = NULL;
    size_t layer_len = 0;

    for (int n = 0; n < hdr->num_channels; n++) {
        const char *s = hdr->channels[n].name;
        const char *dot = strrchr(s, '.');
        size_t len = dot ? dot + 1 - s : 0;
        if (!strcmp(s + len, "R") && (!layer || !len)) {
            layer = s;
            layer_len = len;
        }
    }
    if (!layer)
        return false;
    for (int c = 0; c < 4; c++)
        ch[c] = find_channel(hdr, layer, layer_len, names[c]);
    return true;
}

// Copy one channel of the data window to its place in the display window.
static void copy_exr_channel(struct image *img, int c, const exr_part *part,
                             int src)
{
    const exr_box2i *data = &part->header.data_window;
    const exr_box2i *disp = &part->header.display_window;
    int x0 = MAX(data->min_x, disp->min_x), x1 = MIN(data->max_x, disp->max_x);
    int y0 = MAX(data->min_y, disp->min_y), y1 = MIN(data->max_y, disp->max_y);
    exr_pixel_type type = part->header.channels[src].pixel_type;

    // 64 bits, because y1 can be INT_MAX.
    for (int64_t y = y0; y <= y1; y++) {
        size_t s = (size_t)(y - data->min_y) * part->width + x0 - data->min_x;
        size_t d = ((size_t)(y - disp->min_y) * img->w + x0 - disp->min_x) * 4
                   + c;
        size_t count = (size_t)x1 - x0 + 1;

        if (img->depth == DEPTH_F16) {
            const uint16_t *in = (const uint16_t *)part->images[src] + s;
            uint16_t *out = (uint16_t *)img->pixels + d;
            for (size_t x = 0; x < count; x++)
                out[x * 4] = in[x];
        } else {
            float *out = (float *)img->pixels + d;
            for (size_t x = 0; x < count; x++) {
                if (type == EXR_PIXEL_HALF) {
                    exr_half_to_float((uint16_t *)part->images[src] + s + x,
                                      &out[x * 4], 1);
                } else if (type == EXR_PIXEL_FLOAT) {
                    out[x * 4] = ((float *)part->images[src])[s + x];
                } else {
                    out[x * 4] = (float)((uint32_t *)part->images[src])[s + x];
                }
            }
        }
    }
}

// Alpha is 1 where the file has pixels but no alpha channel.
static void fill_exr_alpha(struct image *img, const exr_header *hdr)
{
    const exr_box2i *data = &hdr->data_window, *disp = &hdr->display_window;
    // 64 bits, because a window can end at INT_MAX.
    for (int64_t y = MAX(data->min_y, disp->min_y);
         y <= MIN(data->max_y, disp->max_y); y++)
    {
        for (int64_t x = MAX(data->min_x, disp->min_x);
             x <= MIN(data->max_x, disp->max_x); x++)
        {
            size_t d = ((size_t)(y - disp->min_y) * img->w + x - disp->min_x)
                       * 4 + 3;
            if (img->depth == DEPTH_F16)
                ((uint16_t *)img->pixels)[d] = 0x3c00;
            else
                ((float *)img->pixels)[d] = 1;
        }
    }
}

static struct image *convert_exr(exr_part *part, char *err, size_t err_len)
{
    exr_header *hdr = &part->header;
    exr_box2i *data = &hdr->data_window, *disp = &hdr->display_window;
    struct image *img = NULL;
    int ch[4];

    if (exr_part_is_luminance_chroma(part)) {
        float *rgba = NULL;
        int w, h;
        exr_result r = exr_part_yc_to_rgba_float(NULL, part, &rgba, &w, &h);
        if (!EXR_OK(r)) {
            snprintf(err, err_len, "%s", exr_result_string(r));
            return NULL;
        }
        img = malloc(sizeof(*img));
        if (!img) {
            free(rgba);
            goto oom;
        }
        *img = (struct image){w, h, DEPTH_F32, rgba};
        return img;
    }

    if (!find_rgba(hdr, ch)) {
        // No color: show luminance, or whatever comes first, as gray.
        int gray = MAX(find_channel(hdr, "", 0, "Y"), 0);
        int alpha = find_channel(hdr, "", 0, "A");
        ch[0] = ch[1] = ch[2] = gray;
        ch[3] = alpha == gray ? -1 : alpha;
    }

    enum image_depth depth = DEPTH_F16;
    for (int c = 0; c < 4; c++) {
        if (ch[c] < 0)
            continue;
        const exr_channel *info = &hdr->channels[ch[c]];
        if (info->x_sampling != 1 || info->y_sampling != 1) {
            snprintf(err, err_len, "subsampled channels are not supported");
            return NULL;
        }
        if (info->pixel_type != EXR_PIXEL_HALF)
            depth = DEPTH_F32;
    }

    // Show the display window, unless the pixels are entirely outside of it.
    if (data->min_x > disp->max_x || data->max_x < disp->min_x ||
        data->min_y > disp->max_y || data->max_y < disp->min_y)
        *disp = *data;

    img = image_alloc(disp->max_x - disp->min_x + 1,
                      disp->max_y - disp->min_y + 1, depth);
    if (!img)
        goto oom;
    memset(img->pixels, 0, (size_t)img->w * img->h * image_pixel_size(img));
    for (int c = 0; c < 4; c++) {
        if (ch[c] >= 0)
            copy_exr_channel(img, c, part, ch[c]);
    }
    if (ch[3] < 0)
        fill_exr_alpha(img, hdr);
    return img;

oom:
    snprintf(err, err_len, "out of memory");
    return NULL;
}

static bool check_box(const exr_box2i *b, char *err, size_t err_len)
{
    return image_check_size((int64_t)b->max_x - b->min_x + 1,
                            (int64_t)b->max_y - b->min_y + 1, err, err_len);
}

static struct image *load_exr(const void *data, size_t size, int threads,
                              char *err, size_t err_len)
{
    exr_reader *rd = NULL;
    struct image *img = NULL;
    int index = -1, ch[4];

    exr_set_num_threads(threads);
    exr_result r = exr_reader_open_memory(data, size, NULL, &rd);
    if (EXR_OK(r))
        r = exr_reader_parse_header(rd);
    if (!EXR_OK(r))
        goto fail;

    // Use the first part with color, or else the first one with pixels.
    for (int n = 0; n < exr_reader_num_parts(rd); n++) {
        const exr_header *hdr = exr_reader_part_header(rd, n);
        if (hdr->part_type == EXR_PART_DEEP_SCANLINE ||
            hdr->part_type == EXR_PART_DEEP_TILED || !hdr->num_channels)
            continue;
        bool color = find_rgba(hdr, ch);
        if (index < 0 || color)
            index = n;
        if (color)
            break;
    }
    if (index < 0) {
        snprintf(err, err_len, "deep EXR images are not supported");
        goto out;
    }

    const exr_header *hdr = exr_reader_part_header(rd, index);
    if (hdr->compression == EXR_COMPRESSION_DWAA ||
        hdr->compression == EXR_COMPRESSION_DWAB) {
        snprintf(err, err_len, "DWAA/DWAB compression is not supported");
        goto out;
    }
    if (!check_box(&hdr->data_window, err, err_len) ||
        !check_box(&hdr->display_window, err, err_len))
        goto out;

    exr_part part = {0};
    r = exr_reader_read_part(rd, index, &part);
    if (!EXR_OK(r))
        goto fail;
    img = convert_exr(&part, err, err_len);
    exr_part_free(NULL, &part);
    goto out;

fail:
    snprintf(err, err_len, "%s", exr_result_string(r));
out:
    exr_reader_close(rd);
    return img;
}

struct image *decode_image(enum image_format format, const void *data,
                           size_t size, int threads, char *err, size_t err_len)
{
    if (format == FORMAT_EXR)
        return load_exr(data, size, threads, err, err_len);
    return load_stb(data, size, format == FORMAT_HDR, err, err_len);
}
