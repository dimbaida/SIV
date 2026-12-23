// Writes the EXR samples. They are committed, so this is only needed to change
// them. From the repository root, on a Mac:
//
//   mkdir -p build/make && cd build/make
//   E=../../third_party/tinyexr
//   ls $E/src/*.c $E/deps/zstd/tinyexr_zstd.c ../../tests/make_exr.c |
//       xargs -P 8 -n 4 clang -std=c11 -O2 -c -I$E/include -I$E/src \
//       -I$E/deps/math -I$E/deps/zstd
//   clang *.o -o make_exr && ./make_exr ../../tests/samples
//
// The result is always the same: tinyexr is built without threads here, and
// pixels only depend on their position.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "exr.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof(*(a))))

enum { R, G, B, A };
// More colors, for files with several layers or parts.
#define SET(n) (4 * (n))

struct channel {
    const char *name;
    int color; // which values it gets
    exr_pixel_type type;
};

#define HALF EXR_PIXEL_HALF
#define FLOAT EXR_PIXEL_FLOAT
#define UINT EXR_PIXEL_UINT

// Files have their channels sorted by name.
static const struct channel rgba_half[] = {
    {"A", A, HALF}, {"B", B, HALF}, {"G", G, HALF}, {"R", R, HALF},
};
static const struct channel rgba_float[] = {
    {"A", A, FLOAT}, {"B", B, FLOAT}, {"G", G, FLOAT}, {"R", R, FLOAT},
};
static const struct channel rgba_uint[] = {
    {"A", A, UINT}, {"B", B, UINT}, {"G", G, UINT}, {"R", R, UINT},
};
static const struct channel rgba_mixed[] = {
    {"A", A, HALF}, {"B", B, HALF}, {"G", G, FLOAT}, {"R", R, HALF},
};
static const struct channel rgb_half[] = {
    {"B", B, HALF}, {"G", G, HALF}, {"R", R, HALF},
};
static const struct channel y_half[] = {
    {"Y", G, HALF},
};
static const struct channel layer_half[] = {
    {"beauty.A", A, HALF}, {"beauty.B", B, HALF},
    {"beauty.G", G, HALF}, {"beauty.R", R, HALF},
};

static const struct channel z_half[] = {
    {"Z", R + SET(1), HALF},
};
static const struct channel other_half[] = {
    {"A", A + SET(2), HALF}, {"B", B + SET(2), HALF},
    {"G", G + SET(2), HALF}, {"R", R + SET(2), HALF},
};
// AAA comes before the plain R, aaa and zzz after it.
static const struct channel layers_half[] = {
    {"A", A, HALF},
    {"AAA.B", B + SET(1), HALF}, {"AAA.G", G + SET(1), HALF},
    {"AAA.R", R + SET(1), HALF},
    {"B", B, HALF}, {"G", G, HALF}, {"R", R, HALF},
    {"aaa.B", B + SET(2), HALF}, {"aaa.G", G + SET(2), HALF},
    {"aaa.R", R + SET(2), HALF},
    {"zzz.B", B + SET(3), HALF}, {"zzz.G", G + SET(3), HALF},
    {"zzz.R", R + SET(3), HALF},
};
static const struct channel two_layers_half[] = {
    {"one.A", A + SET(1), HALF}, {"one.B", B + SET(1), HALF},
    {"one.G", G + SET(1), HALF}, {"one.R", R + SET(1), HALF},
    {"two.A", A + SET(2), HALF}, {"two.B", B + SET(2), HALF},
    {"two.G", G + SET(2), HALF}, {"two.R", R + SET(2), HALF},
};
static const struct channel ya_half[] = {
    {"A", A, HALF}, {"Y", G, HALF},
};

// NaN is 7e00, infinity 7c00, 1 is 3c00, and 8000 is the sign.
#define SPECIAL_W 4
#define SPECIAL_H 2
static const uint16_t special[4][SPECIAL_W * SPECIAL_H] = {
    [R] = {0x7e00, 0x3800, 0xb800, 0x3c00, 0x7c00, 0x3400, 0x8000, 0x4000},
    [G] = {0xfc00, 0x0000, 0x3a00, 0xc200, 0x7e00, 0x3c01, 0xbc00, 0x3000},
    [B] = {0x8000, 0x3500, 0x0001, 0x3bff, 0x3600, 0x7e00, 0x3900, 0x3100},
    [A] = {0x7e00, 0xfe00, 0x7e01, 0x7e02, 0x7e03, 0x7e04, 0x7e05, 0x7e06},
};

static const char *dir;

static void *alloc(size_t count, size_t size)
{
    void *p = calloc(count, size);
    if (!p)
        exit(1);
    return p;
}

// Every pixel of an image has a different value in every channel. n is the
// position of the pixel.
static void set_value(void *pixels, exr_pixel_type type, int color, int n)
{
    // R is 0.5 and up, G 0.25, B 1, A 0.125.
    static const uint16_t base[] = {
        0x3800, 0x3400, 0x3c00, 0x3000,
        0x2c00, 0x4000, 0x2400, 0x2800,
        0x2000, 0x1c00, 0x4400, 0x1800,
        0x1400, 0x4800, 0x1000, 0x0c00,
    };
    if (type == HALF) {
        ((uint16_t *)pixels)[n] = (uint16_t)(base[color] + n);
    } else if (type == FLOAT) {
        // From -0.1 to 1.5, and too precise for half.
        ((float *)pixels)[n] = (n * 257 + color * 70001 - 30000) / 262144.0f;
    } else {
        // Too large for float to be exact, and uses all bits.
        ((uint32_t *)pixels)[n] = n * 1000003u + color * 987654321u + 1;
    }
}

static void write_file(const char *name, exr_compression comp,
                       exr_part *parts, int num_parts)
{
    char path[1024];
    exr_image img = {.num_parts = num_parts, .parts = parts};
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    exr_result r = exr_save_to_file(path, &img, comp);
    if (!EXR_OK(r)) {
        fprintf(stderr, "%s: %s\n", path, exr_result_string(r));
        exit(1);
    }
}

static exr_part make_part(exr_box2i data, exr_box2i disp, int num_channels)
{
    return (exr_part){
        .header = {
            .data_window = data,
            .display_window = disp,
            .pixel_aspect_ratio = 1,
            .screen_window_width = 1,
            .num_channels = num_channels,
            .channels = alloc(num_channels, sizeof(exr_channel)),
        },
        .width = data.max_x - data.min_x + 1,
        .height = data.max_y - data.min_y + 1,
        .images = alloc(num_channels, sizeof(void *)),
    };
}

static void add_channel(exr_part *part, int c, const char *name,
                        exr_pixel_type type, int sampling)
{
    exr_channel *info = &part->header.channels[c];
    snprintf(info->name, sizeof(info->name), "%s", name);
    info->pixel_type = type;
    info->x_sampling = info->y_sampling = sampling;
    part->images[c] = alloc((size_t)part->width * part->height, 4);
}

static void free_part(exr_part *part)
{
    for (int c = 0; c < part->header.num_channels; c++)
        free(part->images[c]);
    free(part->images);
    free(part->header.channels);
}

static exr_part fill_part(exr_box2i data, exr_box2i disp,
                          const struct channel *ch, int count)
{
    exr_part part = make_part(data, disp, count);
    for (int c = 0; c < count; c++) {
        add_channel(&part, c, ch[c].name, ch[c].type, 1);
        for (int n = 0; n < part.width * part.height; n++)
            set_value(part.images[c], ch[c].type, ch[c].color, n);
    }
    return part;
}

static void save_window(const char *name, exr_compression comp, exr_box2i data,
                        exr_box2i disp, const struct channel *ch, int count)
{
    exr_part part = fill_part(data, disp, ch, count);
    write_file(name, comp, &part, 1);
    free_part(&part);
}

static void save(const char *name, exr_compression comp, int w, int h,
                 const struct channel *ch, int count)
{
    exr_box2i box = {0, 0, w - 1, h - 1};
    save_window(name, comp, box, box, ch, count);
}

// The first part has no color, so the second one is the main image.
static void save_multipart(void)
{
    exr_box2i box = {0, 0, 36, 20};
    exr_part parts[] = {
        fill_part(box, box, z_half, COUNT(z_half)),
        fill_part(box, box, rgba_half, COUNT(rgba_half)),
        fill_part(box, box, other_half, COUNT(other_half)),
    };
    write_file("exr_multipart.exr", EXR_COMPRESSION_ZIP, parts, COUNT(parts));
    for (int p = 0; p < COUNT(parts); p++)
        free_part(&parts[p]);
}

static void save_special(void)
{
    exr_box2i box = {0, 0, SPECIAL_W - 1, SPECIAL_H - 1};
    exr_part part = make_part(box, box, 4);
    for (int c = 0; c < 4; c++) {
        add_channel(&part, c, rgba_half[c].name, HALF, 1);
        for (int n = 0; n < SPECIAL_W * SPECIAL_H; n++)
            ((uint16_t *)part.images[c])[n] = special[rgba_half[c].color][n];
    }
    write_file("exr_special.exr", EXR_COMPRESSION_NONE, &part, 1);
    free_part(&part);
}

// Gray 0.5, with a quarter of the pixels for color.
static void save_yc(void)
{
    exr_box2i box = {0, 0, 15, 11};
    exr_part part = make_part(box, box, 3);
    add_channel(&part, 0, "BY", HALF, 2);
    add_channel(&part, 1, "RY", HALF, 2);
    add_channel(&part, 2, "Y", HALF, 1);
    for (int n = 0; n < part.width * part.height; n++)
        ((uint16_t *)part.images[2])[n] = 0x3800;
    write_file("exr_yc.exr", EXR_COMPRESSION_ZIP, &part, 1);
    free_part(&part);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        exr_compression comp;
    } comps[] = {
        {"exr_none.exr", EXR_COMPRESSION_NONE},
        {"exr_rle.exr", EXR_COMPRESSION_RLE},
        {"exr_zips.exr", EXR_COMPRESSION_ZIPS},
        {"exr_zip.exr", EXR_COMPRESSION_ZIP},
        {"exr_piz.exr", EXR_COMPRESSION_PIZ},
        {"exr_pxr24.exr", EXR_COMPRESSION_PXR24},
        {"exr_b44.exr", EXR_COMPRESSION_B44},
        {"exr_zstd.exr", EXR_COMPRESSION_ZSTD},
        {"UPPER.EXR", EXR_COMPRESSION_ZIP},
    };
    const exr_compression zip = EXR_COMPRESSION_ZIP;

    if (argc != 2) {
        fprintf(stderr, "usage: make_exr FOLDER\n");
        return 1;
    }
    dir = argv[1];

    for (int n = 0; n < COUNT(comps); n++)
        save(comps[n].name, comps[n].comp, 37, 21, rgba_half, 4);
    save("exr_float.exr", zip, 37, 21, rgba_float, 4);
    save("exr_uint.exr", zip, 37, 21, rgba_uint, 4);
    save("exr_mixed.exr", zip, 37, 21, rgba_mixed, 4);
    save("exr_noalpha.exr", zip, 37, 21, rgb_half, 3);
    save("exr_y.exr", zip, 37, 21, y_half, 1);
    save("exr_layer.exr", zip, 37, 21, layer_half, 4);
    save("exr_layers.exr", zip, 37, 21, layers_half, COUNT(layers_half));
    save("exr_two_layers.exr", zip, 37, 21, two_layers_half,
         COUNT(two_layers_half));
    save("exr_ya.exr", zip, 37, 21, ya_half, COUNT(ya_half));
    // More than one band of the histogram, in both of its ways to count.
    save("exr_64.exr", zip, 5, 64, rgba_half, 4);
    save("exr_65.exr", zip, 5, 65, rgba_float, 4);
    save("exr_128.exr", zip, 5, 128, rgba_half, 4);

    // Sticks out to the left and at the bottom. Without alpha, because that is
    // filled in only where there are pixels.
    save_window("exr_window.exr", zip, (exr_box2i){5, 27, 30, 50},
                (exr_box2i){10, 20, 46, 40}, rgb_half, 3);
    // To the right and at the top.
    save_window("exr_window2.exr", zip, (exr_box2i){25, 12, 60, 33},
                (exr_box2i){10, 20, 46, 40}, rgba_half, 4);
    save_window("exr_outside.exr", zip, (exr_box2i){100, 50, 119, 62},
                (exr_box2i){0, 0, 36, 20}, rgba_half, 4);
    save_multipart();
    save_special();
    save_yc();
    return 0;
}
