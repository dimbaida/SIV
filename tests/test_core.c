// Tests of core/ that don't fit into the golden files.
//
//   test_core tests/samples              everything except damaged files
//   test_core tests/samples exr_zip.exr  damaged versions of this sample
//
// Ends with the line "passed". With damaged files, the last line shows which
// one it was if it crashes.
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode.h"
#include "load.h"
#include "view.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_core.c:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

// Samples that are also tested with every byte inverted.
static const char *const inverted[] = {
    "exr_zip.exr", "hdr_rgbe.hdr", "tga_rgba_rle.tga",
};

static void test_format(void)
{
    static const char *const system[] = {
        "a.png", "a.jpg", "a.jpeg", "a.bmp", "a.gif", "a.tif", "a.tiff",
    };
    for (size_t n = 0; n < COUNT(system); n++)
        CHECK(image_format(system[n]) == FORMAT_SYSTEM);
    CHECK(image_format("a/b.c/x.PNG") == FORMAT_SYSTEM);
    CHECK(image_format("фото.exr") == FORMAT_EXR);
    CHECK(image_format("C:\\фото.png\\😀.HdR") == FORMAT_HDR);
    CHECK(image_format("a.exr/file") == FORMAT_NONE);
    CHECK(image_format("a.exr\\file") == FORMAT_NONE);
    CHECK(image_format("exr") == FORMAT_NONE);
    CHECK(image_format(".tga") == FORMAT_TGA);
    CHECK(image_format("a.png.txt") == FORMAT_NONE);
    CHECK(image_format("a.exrs") == FORMAT_NONE);
    CHECK(image_format("a.ex") == FORMAT_NONE);
    CHECK(image_format("a.") == FORMAT_NONE);
    CHECK(image_format("") == FORMAT_NONE);
}

// The tested pixel is the last one of 2x2, the others are 0.
static void check_pixel(enum image_depth depth, const void *pixel,
                        const int want_i[4], const float want_f[4])
{
    struct image *img = image_alloc(2, 2, depth);
    if (!CHECK(img))
        return;
    size_t size = image_pixel_size(img);
    memset(img->pixels, 0, size * 4);
    memcpy((char *)img->pixels + size * 3, pixel, size);

    int i[4];
    float f[4];
    image_get_pixel(img, 1, 1, i, f);
    for (int c = 0; c < 4; c++) {
        CHECK(i[c] == want_i[c]);
        CHECK(isnan(want_f[c]) ? isnan(f[c]) : f[c] == want_f[c]);
    }
    image_free(img);
}

static void test_pixels(void)
{
    static const uint8_t u8[4] = {0, 128, 255, 1};
    check_pixel(DEPTH_U8, u8, (int[4]){0, 128, 255, 1},
                (float[4]){0, 128 / 255.0f, 1, 1 / 255.0f});
    static const uint16_t u16[4] = {0, 1, 32768, 65535};
    check_pixel(DEPTH_U16, u16, (int[4]){0, 1, 32768, 65535},
                (float[4]){0, 1 / 65535.0f, 32768 / 65535.0f, 1});

    static const float f32[4] = {NAN, -1, 0.5f, 7};
    static const uint16_t f16[4] = {0x7e00, 0xbc00, 0x3800, 0x4700};
    static const int ints[4] = {0, 0, 128, 255};
    check_pixel(DEPTH_F32, f32, ints, f32);
    check_pixel(DEPTH_F16, f16, ints, f32);
}

static void test_orient(void)
{
    // What 1 2 3 becomes, by orientation.
    //      4 5 6
    static const struct {
        int w, h;
        char pixels[6];
    } want[] = {
        [2] = {3, 2, {3, 2, 1, 6, 5, 4}},
        [3] = {3, 2, {6, 5, 4, 3, 2, 1}},
        [4] = {3, 2, {4, 5, 6, 1, 2, 3}},
        [5] = {2, 3, {1, 4, 2, 5, 3, 6}},
        [6] = {2, 3, {4, 1, 5, 2, 6, 3}},
        [7] = {2, 3, {6, 3, 5, 2, 4, 1}},
        [8] = {2, 3, {3, 6, 2, 5, 1, 4}},
    };
    static const enum image_depth depths[] = {
        DEPTH_U8, DEPTH_U16, DEPTH_F16, DEPTH_F32,
    };
    for (size_t d = 0; d < COUNT(depths); d++) {
        for (int o = 2; o <= 8; o++) {
            struct image *img = image_alloc(3, 2, depths[d]);
            if (!CHECK(img))
                return;
            // Every byte of a pixel is different.
            size_t size = image_pixel_size(img);
            for (size_t n = 0; n < 6 * size; n++)
                ((char *)img->pixels)[n] = (char)(n % size * 7 + n / size + 1);

            img = image_orient(img, o);
            if (!CHECK(img))
                return;
            CHECK(img->w == want[o].w && img->h == want[o].h);
            CHECK(img->depth == depths[d]);
            bool same = true;
            for (size_t n = 0; n < 6 * size; n++) {
                same &= ((char *)img->pixels)[n] ==
                        (char)(n % size * 7 + want[o].pixels[n / size]);
            }
            CHECK(same);
            image_free(img);
        }
    }
}

static void test_check_size(void)
{
    char err[256] = "";
    CHECK(!image_check_size(0, 5, err, sizeof(err)) &&
          !strcmp(err, "image is empty"));
    CHECK(!image_check_size(5, -1, err, sizeof(err)) &&
          !strcmp(err, "image is empty"));
    CHECK(!image_check_size(16385, 1, err, sizeof(err)) &&
          !strcmp(err, "16385x1 is too large, the limit is 16384x16384"));
    CHECK(!image_check_size(1, 5000000000, err, sizeof(err)) &&
          !strcmp(err, "1x5000000000 is too large, the limit is 16384x16384"));
    CHECK(image_check_size(16384, 16384, err, sizeof(err)));
}

static uint32_t channel_total(const struct histogram *hist, int c)
{
    uint32_t total = hist->below[c] + hist->above[c];
    for (int n = 0; n < HIST_BINS; n++)
        total += hist->bins[c][n];
    return total;
}

// Values below, inside and above 0 to 1, but no NaN.
static void fill(struct image *img)
{
    static const float f32[] = {-1, 0, 0.5f, 1, 2};
    static const uint16_t f16[] = {0xbc00, 0, 0x3800, 0x3c00, 0x4000};
    for (size_t n = 0; n < (size_t)img->w * img->h * 4; n++) {
        if (img->depth == DEPTH_U8)
            ((uint8_t *)img->pixels)[n] = (uint8_t)(n * 7);
        else if (img->depth == DEPTH_U16)
            ((uint16_t *)img->pixels)[n] = (uint16_t)(n * 997);
        else if (img->depth == DEPTH_F16)
            ((uint16_t *)img->pixels)[n] = f16[n % COUNT(f16)];
        else
            ((float *)img->pixels)[n] = f32[n % COUNT(f32)];
    }
}

// The same as test_histogram(), with the bands counted from the last one, both
// in one part and in a part for each. No band may be empty.
static void check_backwards(const struct image *img,
                            const struct histogram *want)
{
    static struct histogram hist;
    struct hist_part *one = hist_part_create(img);
    struct hist_part *merged = hist_part_create(img);
    if (!CHECK(one && merged))
        goto done;
    for (int band = hist_bands(img) - 1; band >= 0; band--) {
        struct hist_part *part = hist_part_create(img);
        if (!CHECK(part))
            goto done;
        hist_part_count(part, img, band);
        hist_part_finish(part, img, &hist);
        CHECK(channel_total(&hist, 0) > 0);
        hist_part_count(one, img, band);
        hist_part_merge(merged, part);
        hist_part_free(part);
    }
    hist_part_finish(one, img, &hist);
    CHECK(!memcmp(&hist, want, sizeof(hist)));
    hist_part_finish(merged, img, &hist);
    CHECK(!memcmp(&hist, want, sizeof(hist)));

done:
    hist_part_free(one);
    hist_part_free(merged);
}

static void test_every_pixel_counted(void)
{
    static const enum image_depth depths[] = {
        DEPTH_U8, DEPTH_U16, DEPTH_F16, DEPTH_F32,
    };
    static const int heights[] = {1, 63, 64, 65, 128};
    static struct histogram hist;
    for (size_t d = 0; d < COUNT(depths); d++) {
        for (size_t h = 0; h < COUNT(heights); h++) {
            struct image *img = image_alloc(3, heights[h], depths[d]);
            if (!CHECK(img))
                return;
            fill(img);
            if (CHECK(test_histogram(&hist, img))) {
                for (int c = 0; c < 4; c++)
                    CHECK(channel_total(&hist, c) == 3u * heights[h]);
                check_backwards(img, &hist);
            }
            image_free(img);
        }
    }
}

static void test_not_finite(void)
{
    static const float pixel[4] = {NAN, INFINITY, -INFINITY, 0.5f};
    static struct histogram hist;
    struct image *img = image_alloc(1, 1, DEPTH_F32);
    if (!CHECK(img))
        return;
    memcpy(img->pixels, pixel, sizeof(pixel));
    if (CHECK(test_histogram(&hist, img))) {
        CHECK(channel_total(&hist, 0) == 0 && hist.min[0] > hist.max[0]);
        CHECK(channel_total(&hist, 1) == 1 && hist.above[1] == 1);
        CHECK(channel_total(&hist, 2) == 1 && hist.below[2] == 1);
        CHECK(channel_total(&hist, 3) == 1 && hist.bins[3][128] == 1);
    }
    image_free(img);
}

// -0 and 0 are equal, but the minimum is -0 and the maximum 0 in any order.
static void test_zeros(void)
{
    static struct histogram hist;
    struct image *img = image_alloc(1, 128, DEPTH_F32);
    if (!CHECK(img))
        return;
    float *p = img->pixels;
    for (int n = 0; n < 128 * 4; n++)
        p[n] = (n < 64 * 4) == (n % 2 == 0) ? 0.0f : -0.0f;
    if (CHECK(test_histogram(&hist, img))) {
        for (int c = 0; c < 4; c++)
            CHECK(signbit(hist.min[c]) && !signbit(hist.max[c]));
        check_backwards(img, &hist);
    }
    image_free(img);
}

// Not in the golden files, because each system may round differently.
static void test_luminance_chroma(const char *dir)
{
    char path[1024], err[256] = "";
    snprintf(path, sizeof(path), "%s/exr_yc.exr", dir);
    struct image *img = test_load(path, err, sizeof(err));
    if (!CHECK(img)) {
        fprintf(stderr, "%s: %s\n", path, err);
        return;
    }
    CHECK(img->w == 16 && img->h == 12);
    if (CHECK(img->depth == DEPTH_F32)) {
        const float *p = img->pixels;
        bool gray = true, opaque = true;
        for (int n = 0; n < img->w * img->h; n++) {
            for (int c = 0; c < 3; c++)
                gray &= fabsf(p[n * 4 + c] - 0.5f) <= 1e-5f;
            opaque &= p[n * 4 + 3] == 1;
        }
        CHECK(gray);
        CHECK(opaque);
    }
    image_free(img);
}

static int32_t get32(const char *p)
{
    int32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static void move32(char *p, int offset)
{
    int32_t v = get32(p) + offset;
    memcpy(p, &v, sizeof(v));
}

// Finds the value of an attribute, which follows its name, type and size.
static char *find_attribute(char *data, size_t size, const char *name,
                            const char *type)
{
    size_t name_len = strlen(name) + 1, len = name_len + strlen(type) + 1;
    for (size_t n = 0; n + len + 4 < size; n++) {
        if (!memcmp(data + n, name, name_len) &&
            !strcmp(data + n + name_len, type))
            return data + n + len + 4;
    }
    return NULL;
}

// The same pixels with coordinates up to the largest possible one.
static void test_largest_coordinates(const char *dir, const char *name)
{
    char path[1024], err[256] = "";
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    char *data = test_read_file(path, &size);
    struct image *want = test_load(path, err, sizeof(err)), *img = NULL;
    if (!CHECK(data && want))
        goto done;

    char *windows[] = {
        find_attribute(data, size, "dataWindow", "box2i"),
        find_attribute(data, size, "displayWindow", "box2i"),
    };
    // The last attribute. A 0 and the positions of the chunks follow.
    char *last = find_attribute(data, size, "screenWindowWidth", "float");
    if (!CHECK(windows[0] && windows[1] && last))
        goto done;
    int dx = INT_MAX - (want->w - 1), dy = INT_MAX - (want->h - 1);
    for (int n = 0; n < 2; n++) {
        for (int c = 0; c < 4; c++)
            move32(windows[n] + c * 4, c & 1 ? dy : dx);
    }
    // Every chunk starts with its y. The first one follows the positions.
    char *chunks = last + 5, *end = data + get32(chunks);
    for (char *p = chunks; p < end; p += 8)
        move32(data + get32(p), dy);

    img = decode_image(FORMAT_EXR, data, size, 1, err, sizeof(err));
    if (CHECK(img && img->w == want->w && img->h == want->h &&
              img->depth == want->depth)) {
        CHECK(!memcmp(img->pixels, want->pixels, (size_t)img->w * img->h *
                                                 image_pixel_size(img)));
    }

done:
    image_free(img);
    image_free(want);
    free(data);
}

// A renamed sample would otherwise be skipped silently.
static void test_inverted_exist(const char *dir)
{
    for (size_t n = 0; n < COUNT(inverted); n++) {
        char path[1024];
        size_t size;
        snprintf(path, sizeof(path), "%s/%s", dir, inverted[n]);
        void *data = test_read_file(path, &size);
        if (!CHECK(data && size))
            fprintf(stderr, "%s is missing\n", path);
        free(data);
    }
}

// orig is NULL if the size can be different.
static void check_damaged(enum image_format format, const void *data,
                          size_t len, int threads, const struct image *orig)
{
    char err[256] = "";
    fflush(stdout);
    struct image *img = decode_image(format, data, len, threads, err,
                                     sizeof(err));
    if (!img) {
        printf(" error: %s\n", err);
        CHECK(err[0]);
        return;
    }
    printf(" %dx%d\n", img->w, img->h);
    CHECK(img->w > 0 && img->w <= IMAGE_MAX_SIZE);
    CHECK(img->h > 0 && img->h <= IMAGE_MAX_SIZE);
    if (orig) {
        CHECK(img->w == orig->w && img->h == orig->h);
        CHECK(img->depth == orig->depth);
    }
    int i[4];
    float f[4];
    image_get_pixel(img, 0, 0, i, f);
    image_get_pixel(img, img->w - 1, img->h - 1, i, f);
    image_free(img);
}

static void test_damaged(const char *dir, const char *name)
{
    char path[1024], err[256] = "";
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    enum image_format format = image_format(name);
    char *data = test_read_file(path, &size);
    struct image *img = test_load(path, err, sizeof(err));
    if (!CHECK(data && size && img)) {
        fprintf(stderr, "%s: %s\n", path, err);
        goto done;
    }
    // Like the app, to damage what tinyexr decodes in parallel. Only for
    // these, because starting threads for every version is slow.
    int threads = !strcmp(name, "exr_none.exr") ||
                  !strcmp(name, "exr_zips.exr") ? 4 : 1;

    // Each one gets memory of its exact size, so that the address sanitizer
    // sees reading past the end.
    for (size_t len = 0; len < size; len++) {
        char *copy = malloc(len);
        if (!CHECK(copy))
            goto done;
        memcpy(copy, data, len);
        printf("cut off after %zu:", len);
        // "+X 11" without its last digit is a valid size.
        bool same = strcmp(name, "hdr_rgbe.hdr") || len != 45;
        check_damaged(format, copy, len, threads, same ? img : NULL);
        free(copy);
    }

    bool invert = false;
    for (size_t n = 0; n < COUNT(inverted); n++)
        invert |= !strcmp(name, inverted[n]);
    for (size_t n = 0; invert && n < size; n++) {
        char *copy = malloc(size);
        if (!CHECK(copy))
            goto done;
        memcpy(copy, data, size);
        copy[n] = ~copy[n];
        printf("inverted byte %zu:", n);
        check_damaged(format, copy, size, threads, NULL);
        free(copy);
    }

done:
    image_free(img);
    free(data);
}

static bool view_is(struct view v, double zoom, double x, double y,
                    enum fit fit)
{
    bool ok = v.zoom == zoom && v.x == x && v.y == y && v.fit == fit;
    if (!ok) {
        fprintf(stderr, "view is %.17g %.17g %.17g %d\n", v.zoom, v.x, v.y,
                (int)v.fit);
    }
    return ok;
}

static void test_view_fit(void)
{
    static const enum fit fits[] = {FIT_SHRINK, FIT_WINDOW};
    for (size_t n = 0; n < COUNT(fits); n++) {
        struct view v = {1, 10, 20, FIT_NONE};
        view_fit(&v, fits[n], 800, 600, 1600, 600);
        CHECK(view_is(v, 0.5, 0, 150, fits[n]));
    }
    struct view v = {1, 0, 0, FIT_NONE};
    view_fit(&v, FIT_SHRINK, 800, 600, 400, 300);
    CHECK(view_is(v, 1, 200, 150, FIT_SHRINK));
    view_fit(&v, FIT_WINDOW, 800, 600, 400, 300);
    CHECK(view_is(v, 2, 0, 0, FIT_WINDOW));

    // Odd sizes leave the image between two pixels.
    view_fit(&v, FIT_SHRINK, 801, 601, 400, 300);
    CHECK(view_is(v, 1, 200.5, 150.5, FIT_SHRINK));
    view_fit(&v, FIT_WINDOW, 801, 600, 400, 300);
    CHECK(view_is(v, 2, 0.5, 0, FIT_WINDOW));
    view_fit(&v, FIT_SHRINK, 800, 600, 3, 5);
    CHECK(view_is(v, 1, 398.5, 297.5, FIT_SHRINK));
}

static void test_view_zoom(void)
{
    struct view v = {1, 10, 20, FIT_WINDOW};
    view_set_zoom(&v, 2, 110, 120);
    CHECK(view_is(v, 2, -90, -80, FIT_NONE));

    static const struct {
        double zoom;
        int steps;
        double want;
    } steps[] = {
        {1, 4, 2},
        {1, -4, 0.5},
        {0.9, 1, 1},
        {256, 1, 256},
        {1 / 256.0, -1, 1 / 256.0},
        {200, 8, ZOOM_MAX},
        {0.01, -100, ZOOM_MIN},
    };
    for (size_t n = 0; n < COUNT(steps); n++) {
        v = (struct view){steps[n].zoom, 0, 0, FIT_SHRINK};
        view_step(&v, steps[n].steps, 0, 0);
        CHECK(view_is(v, steps[n].want, 0, 0, FIT_NONE));
    }
    v = (struct view){1, 0, 0, FIT_NONE};
    view_step(&v, 1, 0, 0);
    CHECK(v.zoom == exp2(0.25));
    v = (struct view){0.9, 0, 0, FIT_NONE};
    view_step(&v, -1, 0, 0);
    CHECK(v.zoom == exp2(-0.25));
    // Rounding errors don't add up over many steps.
    for (int dir = -1; dir <= 1; dir += 2) {
        v = (struct view){1, 0, 0, FIT_NONE};
        for (int n = 1; n <= 8 * ZOOM_STEPS; n++) {
            view_step(&v, dir, 0, 0);
            if (!CHECK(v.zoom == exp2(dir * n / (double)ZOOM_STEPS)))
                break;
        }
    }

    v = (struct view){0.9, 10, 20, FIT_WINDOW};
    view_step(&v, 0, 110, 120);
    CHECK(view_is(v, 0.9, 10, 20, FIT_WINDOW));

    // The point of the image under the cursor stays there.
    static const int counts[] = {1, -1, 7, -7};
    for (size_t n = 0; n < COUNT(counts); n++) {
        v = (struct view){0.7, -35.5, 81, FIT_SHRINK};
        double x = 413.5, y = 297.5;
        double px = (x - v.x) / v.zoom, py = (y - v.y) / v.zoom;
        view_step(&v, counts[n], x, y);
        CHECK(v.zoom != 0.7);
        CHECK(fabs((x - v.x) / v.zoom - px) < 1e-9);
        CHECK(fabs((y - v.y) / v.zoom - py) < 1e-9);
    }
}

static void test_view_resize(void)
{
    struct view v = {3, 10, 20, FIT_NONE};
    view_resize(&v, 800, 600, 1000, 701, 40, 30);
    CHECK(view_is(v, 3, 110, 70.5, FIT_NONE));
    // The position also moves without an image, and in a window of 0 pixels.
    view_resize(&v, 1000, 701, 999, 0, 0, 0);
    CHECK(view_is(v, 3, 109.5, -280, FIT_NONE));

    static const enum fit fits[] = {FIT_SHRINK, FIT_WINDOW};
    for (size_t n = 0; n < COUNT(fits); n++) {
        struct view want = {1, 0, 0, FIT_NONE};
        view_fit(&want, fits[n], 1000, 700, 400, 300);
        v = (struct view){3, 10, 20, fits[n]};
        view_resize(&v, 800, 600, 1000, 700, 400, 300);
        CHECK(view_is(v, want.zoom, want.x, want.y, fits[n]));

        // A window of 0 pixels is fit as if it had 1.
        view_fit(&want, fits[n], 1, 1, 400, 300);
        view_resize(&v, 1000, 700, 0, 0, 400, 300);
        CHECK(view_is(v, want.zoom, want.x, want.y, fits[n]));

        // There is nothing to fit without an image.
        view_resize(&v, 0, 0, 1000, 700, 0, 0);
        CHECK(view_is(v, want.zoom, want.x, want.y, fits[n]));
    }
}

static void test_view_origin(void)
{
    int x, y;
    struct view v = {1, 10.5, -0.5, FIT_NONE};
    view_origin(&v, &x, &y);
    CHECK(x == 11 && y == 0);
    v = (struct view){1, 10.49, -0.51, FIT_NONE};
    view_origin(&v, &x, &y);
    CHECK(x == 10 && y == -1);
}

static void check_view_pixel(struct view v, int x, int y, int want_x,
                             int want_y)
{
    int px, py;
    view_pixel(&v, x, y, &px, &py);
    CHECK(px == want_x);
    CHECK(py == want_y);
}

static void test_view_pixel(void)
{
    struct view v = {2, 10, 20, FIT_NONE};
    check_view_pixel(v, 10, 20, 0, 0);
    check_view_pixel(v, 13, 20, 1, 0);
    check_view_pixel(v, 9, 20, -1, 0);

    // The image is drawn at whole pixels: here at 11/-10, then at 10/20.
    v = (struct view){1, 10.5, -10.5, FIT_NONE};
    check_view_pixel(v, 10, -10, -1, 0);
    check_view_pixel(v, 11, -11, 0, -1);
    v = (struct view){0.25, 10.4, 19.6, FIT_NONE};
    check_view_pixel(v, 10, 20, 2, 2);
    check_view_pixel(v, 13, 23, 14, 14);
    check_view_pixel(v, 9, 19, -2, -2);
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: test_core SAMPLES [NAME]\n");
        return 1;
    }
    if (argc == 3) {
        test_damaged(argv[1], argv[2]);
    } else {
        test_format();
        test_pixels();
        test_orient();
        test_check_size();
        test_every_pixel_counted();
        test_not_finite();
        test_zeros();
        test_luminance_chroma(argv[1]);
        test_largest_coordinates(argv[1], "exr_none.exr");
        test_largest_coordinates(argv[1], "exr_noalpha.exr");
        test_inverted_exist(argv[1]);
        test_view_fit();
        test_view_zoom();
        test_view_resize();
        test_view_origin();
        test_view_pixel();
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
