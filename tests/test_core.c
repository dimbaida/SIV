// Tests of core/ that don't fit into the golden files.
//
//   test_core tests/samples              everything except damaged files
//   test_core tests/samples exr_zip.exr  damaged versions of this sample
//   test_core tests/info icc.jpg info    their file information
//
// The first one also reads tests/info.
//
// Ends with the line "passed". With damaged files, the last line shows which
// one it was if it crashes.
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#endif

#include "decode.h"
#include "describe.h"
#include "icc.h"
#include "load.h"
#include "panel.h"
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

// Ends the program if it hangs. Only counts the time that this process really
// computes, so it doesn't matter how busy the system is. Everything that this
// is for needs a few seconds at most.
static void limit_cpu_time(void)
{
    enum { SECONDS = 60 };
#ifdef _WIN32
    JOBOBJECT_BASIC_LIMIT_INFORMATION limit = {
        .PerProcessUserTimeLimit.QuadPart = SECONDS * 10000000ll,
        .LimitFlags = JOB_OBJECT_LIMIT_PROCESS_TIME,
    };
    HANDLE job = CreateJobObjectW(NULL, NULL);
    CHECK(job && SetInformationJobObject(job, JobObjectBasicLimitInformation,
                                         &limit, sizeof(limit)) &&
          AssignProcessToJobObject(job, GetCurrentProcess()));
#else
    struct rlimit limit = {SECONDS, SECONDS};
    CHECK(!setrlimit(RLIMIT_CPU, &limit));
#endif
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

static char info_text[3 * 4096];

// info is only for FORMAT_SYSTEM.
static void describe(enum image_format format, const struct system_info *info,
                     const void *data, size_t size)
{
    static const struct date unknown;
    struct test_memory memory = {data, size, 0};
    struct source src = test_source(&memory);
    if (format == FORMAT_SYSTEM)
        describe_system(info, &src, &unknown, info_text, sizeof(info_text));
    else
        describe_image(format, &src, &unknown, info_text, sizeof(info_text));
}

static bool has_line(const char *line)
{
    size_t len = strlen(line);
    for (const char *p = info_text; p; p = strchr(p, '\n')) {
        p += *p == '\n';
        if (!strncmp(p, line, len) && (!p[len] || p[len] == '\n'))
            return true;
    }
    return false;
}

static void check_line(const char *line, int source_line)
{
    if (!check(has_line(line), "has_line()", source_line))
        fprintf(stderr, "no \"%s\" in:\n%s\n", line, info_text);
}

static void describe_hdr(const char *name, const char *value)
{
    char data[1024];
    snprintf(data, sizeof(data), "#?RADIANCE\n%s=%s\n\n-Y 3 +X 4\n", name,
             value);
    describe(FORMAT_HDR, NULL, data, strlen(data));
}

#define CHECK_LINE(name, value, line) \
    (describe_hdr(name, value), check_line(line, __LINE__))

// A letter of 2 bytes.
#define ZH "\xd0\x96"
#define ZH10 ZH ZH ZH ZH ZH ZH ZH ZH ZH ZH

static void test_info_text(void)
{
    CHECK_LINE("owner", ZH "\t1", "owner         " ZH " 1");
    CHECK_LINE("owner", "a\xff" "b", "owner         a?b");
    CHECK_LINE("owner", "\r1 \r", "owner          1");
    // Cut off, overlong, a surrogate and more than U+10FFFF.
    CHECK_LINE("owner", "\xd0", "owner         ?");
    CHECK_LINE("owner", "\xe2\x82" "a", "owner         ??a");
    CHECK_LINE("owner", "\xc0\x80", "owner         ??");
    CHECK_LINE("owner", "\xed\xa0\x80", "owner         ???");
    CHECK_LINE("owner", "\xf4\x90\x80\x80", "owner         ????");
    CHECK_LINE("owner", "\xf0\x9f\x98\x80", "owner         \xf0\x9f\x98\x80");
    // U+0085, U+2028 and U+2029 are line breaks too.
    CHECK_LINE("owner", "1\xc2\x85" "2\xe2\x80\xa8" "3\xe2\x80\xa9" "4",
               "owner         1 2 3 4");

    // Lengths are in characters, not in bytes.
    CHECK_LINE("owner", ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH ZH,
               "owner         " ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH ZH);
    CHECK_LINE("owner", ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH10 ZH10,
               "owner         " ZH10 ZH10 ZH10 ZH10 ZH10 ZH10
               ZH ZH ZH ZH ZH ZH ZH ZH ZH "...");
    CHECK_LINE(ZH "\t" ZH, "1", ZH " " ZH "           1");
    CHECK_LINE("fourteen chars", "1", "fourteen chars 1");
    describe_hdr("owner", " \t ");
    CHECK(!strstr(info_text, "owner"));
}

static void test_info_buffer(void)
{
    static const char data[] = "#?RADIANCE\n" ZH ZH "=" ZH ZH ZH "\n\n";
    static const struct date unknown;
    describe(FORMAT_HDR, NULL, data, sizeof(data) - 1);
    size_t full = strlen(info_text);
    for (size_t len = 0; len <= full + 1; len++) {
        char *buf = malloc(len);
        if (!CHECK(buf || !len))
            return;
        struct test_memory memory = {data, sizeof(data) - 1, 0};
        struct source src = test_source(&memory);
        describe_image(FORMAT_HDR, &src, &unknown, buf, len);
        if (len) {
            // Everything that fits, without a part of a character.
            size_t got = strlen(buf);
            CHECK(got < len && got + 2 >= len);
            CHECK(!strncmp(buf, info_text, got));
            CHECK((info_text[got] & 0xc0) != 0x80);
        }
        free(buf);
    }
    describe_error("can't open\nthe file", info_text, 200);
    CHECK(!strcmp(info_text, "Error         can't open the file"));
}

static void test_info_copy(void)
{
    static const struct {
        const char *src;
        size_t len;
        const char *want;
    } copies[] = {
        {"", 1, ""}, {"ab", 1, ""}, {"ab", 2, "a"}, {"ab", 3, "ab"},
        {"ab", 9, "ab"}, {ZH ZH, 5, ZH ZH}, {ZH ZH, 4, ZH}, {ZH ZH, 3, ZH},
        {ZH ZH, 2, ""}, {"a\xf0\x9f\x98\x80", 6, "a\xf0\x9f\x98\x80"},
        {"a\xf0\x9f\x98\x80", 5, "a"}, {"a\xf0\x9f\x98\x80", 3, "a"},
    };
    for (size_t n = 0; n < COUNT(copies); n++) {
        char *buf = malloc(copies[n].len);
        if (!CHECK(buf))
            return;
        describe_copy(buf, copies[n].len, copies[n].src);
        CHECK(!strcmp(buf, copies[n].want));
        free(buf);
    }
    // Not valid at all. Only has to end inside of the buffer.
    for (size_t len = 1; len < 8; len++) {
        char *buf = malloc(len);
        if (!CHECK(buf))
            return;
        describe_copy(buf, len, "\x80\x80\x80\x80\x80\x80\x80");
        CHECK(memchr(buf, 0, len));
        free(buf);
    }
}

static bool read_nothing(void *user, uint64_t pos, void *dst, size_t len)
{
    (void)user, (void)pos, (void)dst, (void)len;
    return false;
}

static void test_info_file(void)
{
    static const struct {
        uint64_t size;
        const char *line;
    } sizes[] = {
        {0, "File size     0 bytes"},
        {1023, "File size     1023 bytes"},
        {1024, "File size     1.00 KB (1024 bytes)"},
        {10239, "File size     9.99 KB (10239 bytes)"},
        {10240, "File size     10.0 KB (10240 bytes)"},
        // The next three are from the documentation of StrFormatByteSizeW().
        {23506, "File size     22.9 KB (23506 bytes)"},
        {2400016, "File size     2.28 MB (2400016 bytes)"},
        {2400000000, "File size     2.23 GB (2400000000 bytes)"},
        {1023999, "File size     999 KB (1023999 bytes)"},
        {1024000, "File size     0.97 MB (1024000 bytes)"},
        {1ull << 40, "File size     1.00 TB (1099511627776 bytes)"},
    };
    struct date date = {2026, 1, 2, 3, 4, 5};
    for (size_t n = 0; n < COUNT(sizes); n++) {
        struct source src = {NULL, sizes[n].size, read_nothing};
        describe_image(FORMAT_TGA, &src, &date, info_text, sizeof(info_text));
        check_line(sizes[n].line, __LINE__);
        check_line("Modified      2026-01-02 03:04:05", __LINE__);
        describe_system(NULL, &src, &date, info_text, sizeof(info_text));
        check_line("Format        not recognized", __LINE__);
        check_line(sizes[n].line, __LINE__);
    }
    describe(FORMAT_TGA, NULL, "", 0);
    CHECK(!strstr(info_text, "Modified"));
}

static void test_info_hdr_size(void)
{
    static const struct {
        const char *size, *line;
    } lines[] = {
        {"-Y 3 +X 4", "Resolution    4x3, aspect 4:3 = 1.333"},
        {"+X 4 -Y 3", "Resolution    4x3, aspect 4:3 = 1.333"},
        {"-Y 3 +X 2147483647",
         "Resolution    2147483647x3, 6442.45 MP, aspect 2147483647:3 = "
         "7.158e+08"},
        {"-Y 3 +X 2147483648", NULL},
        {"-Y 3 +X 99999999999999999999", NULL},
        {"-Y 3 -Y 4", NULL},
        {"-Y 3 +X -4", NULL},
        {"-Y 3 +X 0", NULL},
        {"-Y 3 +X", NULL},
        {"-Y", NULL},
        {"", NULL},
    };
    for (size_t n = 0; n < COUNT(lines); n++) {
        char data[128];
        snprintf(data, sizeof(data), "#?RADIANCE\n\n%s", lines[n].size);
        describe(FORMAT_HDR, NULL, data, strlen(data));
        if (lines[n].line)
            check_line(lines[n].line, __LINE__);
        else
            CHECK(!strstr(info_text, "Resolution"));
        check_line("Gamma         1 (linear)", __LINE__);
    }
}

// Writes the same text for numbers on every system, also for these.
static void test_info_attributes(const char *dir)
{
    static const struct {
        uint32_t bits;
        const char *line;
    } floats[] = {
        {0x7fc00000, "testFloat     nan"}, {0xffc00000, "testFloat     nan"},
        {0x7f800001, "testFloat     nan"}, {0x7f800000, "testFloat     inf"},
        {0xff800000, "testFloat     -inf"}, {0x80000000, "testFloat     -0"},
        {0x7f7fffff, "testFloat     3.40282e+38"},
    };
    // Attributes that get shorter than their type, or empty.
    static const struct {
        const char *name, *type;
        int size, remove;
    } shorter[] = {
        {"testString", "string", 12, 12}, {"testFloat", "float", 4, 4},
        {"testFloat", "float", 4, 1}, {"testInt", "int", 4, 4},
        {"testInt", "int", 4, 3}, {"testV2f", "v2f", 8, 8},
        {"testV2f", "v2f", 8, 4}, {"testV3f", "v3f", 12, 4},
        {"testV2i", "v2i", 8, 1}, {"testRational", "rational", 8, 4},
    };
    char path[1024];
    size_t size;
    snprintf(path, sizeof(path), "%s/../info/attributes.exr", dir);
    char *data = test_read_file(path, &size);
    if (!CHECK(data))
        return;
    for (size_t n = 0; n < COUNT(shorter); n++) {
        char *copy = malloc(size);
        if (!CHECK(copy))
            break;
        memcpy(copy, data, size);
        char *value = find_attribute(copy, size, shorter[n].name,
                                     shorter[n].type);
        if (CHECK(value)) {
            char *end = value + shorter[n].size;
            move32(value - 4, -shorter[n].remove);
            memmove(end - shorter[n].remove, end, copy + size - end);
            describe(FORMAT_EXR, NULL, copy, size - shorter[n].remove);
            CHECK(!strstr(info_text, shorter[n].name));
            check_line("zExtraAttribute01 1", __LINE__);
        }
        free(copy);
    }
    char *value = find_attribute(data, size, "testFloat", "float");
    for (size_t n = 0; CHECK(value) && n < COUNT(floats); n++) {
        memcpy(value, &floats[n].bits, 4);
        describe(FORMAT_EXR, NULL, data, size);
        check_line(floats[n].line, __LINE__);
    }
    free(data);
}

static void test_info_taken(void)
{
    static const char *const unusual[] = {
        "", "2020", "0000:00:00 00:00:00", "    :  :     :  :  ",
        "2020:13:02 03:04:05", "2020:00:02 03:04:05", "2020:01:32 03:04:05",
        "2020:01:00 03:04:05", "2020:01:02 24:04:05", "2020:01:02 03:60:05",
        "2020:01:02 03:04:60", "2020:01:02 03:04:05 ", "2020-01-02 03:04:05",
        "2020:01:02 03:04:0",
    };
    struct system_info info = {
        .format = "other", .taken = "2020:01:02 03:04:05",
    };
    describe(FORMAT_SYSTEM, &info, "", 0);
    check_line("Taken         2020-01-02 03:04:05", __LINE__);
    for (size_t n = 0; n < COUNT(unusual); n++) {
        snprintf(info.taken, sizeof(info.taken), "%s", unusual[n]);
        describe(FORMAT_SYSTEM, &info, "", 0);
        CHECK(!strstr(info_text, "Taken"));
    }
}

// What a decoder could make up if the file has no profile.
static const struct icc made_up = {
    .valid = true, .name = "made up", .gamma = "7", .space = "RGB ",
    .major = 2,
};

// data with count times value inserted at pos, as a JPG or PNG with a made-up
// profile.
static void describe_filled(const char *format, const void *data, size_t size,
                            size_t pos, int value, size_t count)
{
    struct system_info info = {.format = format, .icc = made_up};
    char *copy = malloc(size + count);
    if (!CHECK(copy))
        return;
    memcpy(copy, data, pos);
    memset(copy + pos, value, count);
    memcpy(copy + pos + count, (const char *)data + pos, size - pos);
    describe(FORMAT_SYSTEM, &info, copy, size + count);
    free(copy);
}

// However many bytes are between the segments of a JPG, they don't hide the
// profile. Without reaching the pixels, nobody knows that there is none.
static void test_info_fill(const char *dir)
{
    static const struct {
        const char *name, *color;
    } files[] = {
        {"icc.jpg", "Color space   made up"},
        {"plain.jpg", "Color space   not specified, shown as sRGB"},
    };
    static const size_t counts[] = {1, 4090, 4096, 5000, 1000000};
    for (size_t n = 0; n < COUNT(files); n++) {
        char path[1024];
        size_t size;
        snprintf(path, sizeof(path), "%s/../info/%s", dir, files[n].name);
        char *data = test_read_file(path, &size);
        if (!CHECK(data))
            return;
        for (size_t i = 0; i < 2 * COUNT(counts); i++) {
            describe_filled("JPEG", data, size, 2, i % 2 ? 0xff : 0,
                            counts[i / 2]);
            check_line(files[n].color, __LINE__);
            check_line("Compression   JPEG, baseline, chroma 4:4:4", __LINE__);
        }
        free(data);
    }

    // A chunk that is longer than the file, before the pixels.
    static const char png[] = "\x89PNG\r\n\x1a\n\x7f\0\0\0tEXt\0\0\0\0IDAT";
    describe_filled("PNG", png, sizeof(png), 0, 0, 0);
    check_line("Color space   made up", __LINE__);
    // The same one with a valid length.
    static const char valid[] = "\x89PNG\r\n\x1a\n\0\0\0\0tEXt\0\0\0\0"
                                "\0\0\0\1IDAT";
    describe_filled("PNG", valid, sizeof(valid), 0, 0, 0);
    check_line("Color space   not specified, shown as sRGB", __LINE__);
}

// What is said if the app can't read a profile that could be there.
static void test_info_unsure(const char *dir)
{
    static const char unknown[] = "Color space   unknown, shown as sRGB";
    static const char missing[] = "Color space   not specified, shown as sRGB";
    static const struct {
        const char *name, *format;
        int exif_space;
        size_t len; // 0 for the whole file
        const char *color, *gamma; // NULL if there is no such line
    } files[] = {
        {"anim.gif", "GIF", 0, 0, unknown, NULL},
        {"rgb.bmp", "BMP", 0, 0, unknown, NULL},
        {"icc_table.tif", "TIFF", 0, 0, unknown, NULL},
        {"icc_v2.png", "PNG", 0, 0, unknown, NULL},
        {"icc.jpg", "JPEG", 0, 0, unknown, NULL},
        // Searched up to the pixels, and only up to the header.
        {"plain.png", "PNG", 0, 0, missing, "Gamma         not specified"},
        {"plain.jpg", "JPEG", 0, 0, missing, "Gamma         not specified"},
        {"plain.png", "PNG", 0, 33, unknown, NULL},
        {"plain.jpg", "JPEG", 0, 20, unknown, NULL},
        // Something else says it.
        {"cicp.png", "PNG", 0, 0, "Color space   Display P3 (cICP)",
         "Gamma         sRGB curve (about 2.2)"},
        {"srgb.png", "PNG", 0, 0, "Color space   sRGB",
         "Gamma         sRGB curve (about 2.2)"},
        {"gamma.png", "PNG", 0, 0, missing,
         "Gamma         2.2 (stored as 0.45455)"},
        // With gAMA, but without the pixels.
        {"gamma.png", "PNG", 0, 49, unknown,
         "Gamma         2.2 (stored as 0.45455)"},
        {"icc.jpg", "JPEG", 1, 0, "Color space   sRGB",
         "Gamma         sRGB curve (about 2.2)"},
        {"icc.jpg", "JPEG", 2, 0, "Color space   Adobe RGB (EXIF)",
         "Gamma         2.2"},
    };
    for (size_t n = 0; n < COUNT(files); n++) {
        char path[1024];
        size_t size;
        snprintf(path, sizeof(path), "%s/../info/%s", dir, files[n].name);
        void *data = test_read_file(path, &size);
        struct system_info info = {
            .format = files[n].format, .exif_space = files[n].exif_space,
            .icc_unsure = true,
        };
        if (!CHECK(data))
            continue;
        describe(FORMAT_SYSTEM, &info, data, files[n].len ? files[n].len :
                                                            size);
        check_line(files[n].color, __LINE__);
        if (files[n].gamma)
            check_line(files[n].gamma, __LINE__);
        else
            CHECK(!strstr(info_text, "Gamma"));
        // A PNG or JPG gives the same without the flag. Other files are only
        // unsure with it.
        char want[sizeof(info_text)];
        memcpy(want, info_text, sizeof(want));
        info.icc_unsure = false;
        describe(FORMAT_SYSTEM, &info, data, files[n].len ? files[n].len :
                                                            size);
        if (!strcmp(files[n].format, "PNG") || !strcmp(files[n].format, "JPEG"))
            CHECK(!strcmp(info_text, want));
        else
            check_line(missing, __LINE__);
        info.icc_unsure = true;
        // The flag doesn't matter if the profile could be read.
        info.icc = made_up;
        describe(FORMAT_SYSTEM, &info, data, size);
        CHECK(!strstr(info_text, "unknown"));
        free(data);
    }

    // Too short for the number of the part, so nobody knows what it was.
    static const char cut[] = "\xff\xd8\xff\xe2\0\x0eICC_PROFILE\0\xff\xd9";
    static const struct system_info jpeg = {.format = "JPEG"};
    describe(FORMAT_SYSTEM, &jpeg, cut, sizeof(cut) - 1);
    check_line(unknown, __LINE__);
    CHECK(!strstr(info_text, "Gamma"));

    static const struct system_info linear = {
        .format = "other", .is_float = true, .icc_unsure = true,
    };
    describe(FORMAT_SYSTEM, &linear, "", 0);
    CHECK(!strcmp(info_text, "Format        other\n"
                             "File size     0 bytes\n"
                             "Color space   unknown, shown as linear"));
}

static int count_lines(const char *start)
{
    int count = 0;
    for (const char *p = info_text; p; p = strchr(p, '\n')) {
        p += *p == '\n';
        count += !strncmp(p, start, strlen(start));
    }
    return count;
}

// The line of a gAMA chunk has another name if there is a "Gamma" already.
static void test_info_gamma(const char *dir)
{
    enum { HEADER = 33, GAMMA = 16 }; // the first chunk, and gAMA after it
    char path[1024], both[2048];
    size_t gamma_size, icc_size;
    snprintf(path, sizeof(path), "%s/../info/gamma.png", dir);
    char *gamma = test_read_file(path, &gamma_size);
    snprintf(path, sizeof(path), "%s/../info/icc_v2.png", dir);
    char *icc = test_read_file(path, &icc_size);
    if (!CHECK(gamma && icc && icc_size + GAMMA <= sizeof(both)))
        goto done;
    memcpy(both, icc, HEADER);
    memcpy(both + HEADER, gamma + HEADER, GAMMA);
    memcpy(both + HEADER + GAMMA, icc + HEADER, icc_size - HEADER);

    // With a profile, and with one that can't be read.
    struct system_info info = {.format = "PNG", .icc = made_up};
    describe(FORMAT_SYSTEM, &info, both, icc_size + GAMMA);
    check_line("Gamma         7", __LINE__);
    check_line("gAMA chunk    2.2 (stored as 0.45455)", __LINE__);
    info = (struct system_info){.format = "PNG", .icc_unsure = true};
    describe(FORMAT_SYSTEM, &info, both, icc_size + GAMMA);
    check_line("Color space   unknown, shown as sRGB", __LINE__);
    check_line("Gamma         2.2 (stored as 0.45455)", __LINE__);
    CHECK(count_lines("Gamma ") == 1);

    // The search ends before the pixels, and the system knows a profile.
    info = (struct system_info){.format = "PNG", .icc = made_up};
    describe(FORMAT_SYSTEM, &info, gamma, HEADER + GAMMA);
    check_line("Gamma         7", __LINE__);
    check_line("gAMA chunk    2.2 (stored as 0.45455)", __LINE__);
    CHECK(count_lines("Gamma ") == 1);
    // EXIF data in a PNG.
    for (int space = 1; space <= 2; space++) {
        info = (struct system_info){.format = "PNG", .exif_space = space};
        describe(FORMAT_SYSTEM, &info, gamma, gamma_size);
        check_line("gAMA chunk    2.2 (stored as 0.45455)", __LINE__);
        CHECK(count_lines("Gamma ") == 1);
    }

done:
    free(gamma);
    free(icc);
}

static void test_info_sof(void)
{
    static const struct {
        int marker;
        const char *line;
    } sofs[] = {
        {0xc0, "Compression   JPEG, baseline, gray"},
        {0xc1, "Compression   JPEG, extended, gray"},
        {0xc2, "Compression   JPEG, progressive, gray"},
        {0xc3, "Compression   JPEG, lossless, gray"},
        {0xc5, "Compression   JPEG, extended, gray"},
        {0xc9, "Compression   JPEG, extended, arithmetic coding, gray"},
        {0xca, "Compression   JPEG, progressive, arithmetic coding, gray"},
        {0xcb, "Compression   JPEG, lossless, arithmetic coding, gray"},
        {0xcf, "Compression   JPEG, lossless, arithmetic coding, gray"},
        {0xc4, NULL}, {0xc8, NULL}, {0xcc, NULL},
    };
    char data[] = "\xff\xd8\xff\xc0\0\x0b\x08\0\1\0\1\1\1\x11\0\xff\xd9";
    for (size_t n = 0; n < COUNT(sofs); n++) {
        data[3] = (char)sofs[n].marker;
        describe_filled("JPEG", data, sizeof(data) - 1, 0, 0, 0);
        if (sofs[n].line)
            check_line(sofs[n].line, __LINE__);
        else
            CHECK(!strstr(info_text, "Compression"));
        check_line("Color space   not specified, shown as sRGB", __LINE__);
    }
}

static void test_info_system(const char *dir)
{
    static const struct {
        const char *name, *format;
        const char *lines[4];
    } files[] = {
        {"plain.png", "PNG", {
            "Stored as     RGB, 8 bits per channel", "Compression   Deflate",
            "Color space   not specified, shown as sRGB",
            "Gamma         not specified"}},
        {"interlaced.png", "PNG", {
            "Stored as     RGBA, 16 bits per channel, interlaced"}},
        {"cicp.png", "PNG", {
            "Color space   Display P3 (cICP)",
            "Gamma         sRGB curve (about 2.2)"}},
        {"srgb.png", "PNG", {
            "Stored as     palette, 8 bits per index", "Color space   sRGB",
            "Gamma         sRGB curve (about 2.2)",
            "gAMA chunk    2.2 (stored as 0.45455)"}},
        {"gamma.png", "PNG", {
            "Color space   not specified, shown as sRGB",
            "Gamma         2.2 (stored as 0.45455)"}},
        {"icc_v2.png", "PNG", {
            "Color space   made up", "Gamma         7",
            "ICC profile   version 2.0, RGB"}},
        {"icc.jpg", "JPEG", {
            "Color space   made up", "Gamma         7",
            "ICC profile   version 2.0, RGB",
            "Compression   JPEG, baseline, chroma 4:4:4"}},
        {"icc_parts.jpg", "JPEG", {"Color space   made up"}},
        {"plain.jpg", "JPEG", {
            "Color space   not specified, shown as sRGB",
            "Gamma         not specified"}},
        {"exif.jpg", "JPEG", {
            "Color space   Adobe RGB (EXIF)", "Gamma         2.2"}},
        {"icc_table.tif", "TIFF", {
            "Color space   made up", "ICC profile   version 2.0, RGB"}},
        {"s420.jpg", "JPEG", {"Compression   JPEG, baseline, chroma 4:2:0"}},
        {"s422.jpg", "JPEG", {"Compression   JPEG, baseline, chroma 4:2:2"}},
        {"gray.jpg", "JPEG", {"Compression   JPEG, baseline, gray"}},
        {"progressive.jpg", "JPEG", {
            "Compression   JPEG, progressive, chroma 4:4:4"}},
    };
    for (size_t n = 0; n < COUNT(files); n++) {
        char path[1024];
        size_t size;
        snprintf(path, sizeof(path), "%s/../info/%s", dir, files[n].name);
        void *data = test_read_file(path, &size);
        struct system_info info = {
            .format = files[n].format, .icc = made_up, .photometric = -1,
            .exif_space = strcmp(files[n].name, "exif.jpg") ? 0 : 2,
        };
        if (!CHECK(data))
            continue;
        describe(FORMAT_SYSTEM, &info, data, size);
        for (int i = 0; i < 4 && files[n].lines[i]; i++)
            check_line(files[n].lines[i], __LINE__);
        free(data);
    }

    // Segments after the size count too, but not those after the pixels, and
    // not other kinds of APP2.
    static const char start[] = "\xff\xd8\xff\xc0\0\x0b\x08\0\1\0\1\1\1\x11";
    static const struct {
        char data[24];
        bool has_icc;
    } segments[] = {
        {"\xff\xe2\0\x10ICC_PROFILE\0\1\1", true},
        {"\xff\xe2\0\x10ICC_PROFILX\0\1\1\xff\xd9", false},
        {"\xff\xe1\0\x10ICC_PROFILE\0\1\1\xff\xd9", false},
        {"\xff\xda\0\2\xff\xe2\0\x10ICC_PROFILE\0\1\1", false},
    };
    for (size_t n = 0; n < COUNT(segments); n++) {
        // A 0 for the table of the only component comes before the segment.
        char data[sizeof(start) + sizeof(segments[n].data)];
        memcpy(data, start, sizeof(start));
        memcpy(data + sizeof(start), segments[n].data,
               sizeof(segments[n].data));
        struct system_info info = {.format = "JPEG", .icc = made_up};
        describe(FORMAT_SYSTEM, &info, data, sizeof(data));
        check_line("Compression   JPEG, baseline, gray", __LINE__);
        CHECK(has_line("Color space   made up") == segments[n].has_icc);
    }

    // Everything that only the system knows, in the right order.
    static const struct system_info all = {
        .format = "TIFF", .w = 4, .h = 3, .pixel_format = "24bpp BGR",
        .frames = 2, .orientation = 6, .dpi_x = 96, .dpi_y = 96,
        .dpi_unsure = true, .exif_space = 2, .compression = 5,
        .photometric = 2, .predictor = true, .planar = true, .tiled = true,
        .camera = "a\nb", .software = "c", .exposure = 0.004, .aperture = 2.8,
        .iso = 100, .focal = 35, .taken = "2020:01:02 03:04:05",
    };
    describe(FORMAT_SYSTEM, &all, "", 0);
    CHECK(!strcmp(info_text,
                  "Format        TIFF\n"
                  "File size     0 bytes\n"
                  "Resolution    4x3, aspect 4:3 = 1.333\n"
                  "Pixel format  24bpp BGR\n"
                  "Compression   LZW + predictor\n"
                  "Layout        RGB, planar, tiled\n"
                  "Color space   Adobe RGB (EXIF)\n"
                  "Gamma         2.2\n"
                  "Density       96x96 DPI (or not specified)\n"
                  "Orientation   EXIF 6 (applied)\n"
                  "Frames        2, showing the first\n"
                  "Camera        a b\n"
                  "Exposure      1/250 s\n"
                  "Aperture      f/2.8\n"
                  "ISO           100\n"
                  "Focal length  35 mm\n"
                  "Taken         2020-01-02 03:04:05\n"
                  "Software      c"));
    // The limit is in characters, also for the largest ones.
#define EMOJI "\xf0\x9f\x98\x80"
#define EMOJI8 EMOJI EMOJI EMOJI EMOJI EMOJI EMOJI EMOJI EMOJI
#define EMOJI72 EMOJI8 EMOJI8 EMOJI8 EMOJI8 EMOJI8 EMOJI8 EMOJI8 EMOJI8 EMOJI8
    static const struct system_info longest = {
        .format = "other", .camera = EMOJI72, .software = EMOJI72 EMOJI,
        .icc = {.valid = true, .name = EMOJI72},
    };
    describe(FORMAT_SYSTEM, &longest, "", 0);
    check_line("Camera        " EMOJI72, __LINE__);
    check_line("Color space   " EMOJI72, __LINE__);
    CHECK(strstr(info_text, "Software") && strstr(info_text, EMOJI "..."));

    // Unknown or impossible values have no line.
    static const struct system_info none = {
        .format = "TIFF", .photometric = -1, .is_float = true, .dpi_x = NAN,
        .dpi_y = NAN, .exposure = INFINITY, .aperture = NAN, .iso = -1,
    };
    describe(FORMAT_SYSTEM, &none, "", 0);
    CHECK(!strcmp(info_text,
                  "Format        TIFF\n"
                  "File size     0 bytes\n"
                  "Color space   not specified, shown as linear\n"
                  "Gamma         not specified"));
}

// A file of 4 GB: first start, then pattern again and again.
struct endless {
    const char *start, *pattern;
    size_t start_len, pattern_len;
    int reads;
};

static bool read_endless(void *user, uint64_t pos, void *dst, size_t len)
{
    struct endless *e = user;
    test_count_read(&e->reads);
    for (size_t n = 0; n < len; n++, pos++) {
        ((char *)dst)[n] = pos < e->start_len ? e->start[pos] :
            e->pattern[(pos - e->start_len) % e->pattern_len];
    }
    return true;
}

// Not a million reads, and an end.
static void test_info_endless(void)
{
#define BYTES(s) s, sizeof(s) - 1
    static const struct {
        enum image_format format;
        const char *system, *start;
        size_t start_len;
        const char *pattern;
        size_t pattern_len;
    } files[] = {
        {FORMAT_SYSTEM, "PNG", BYTES("\x89PNG\r\n\x1a\n"),
         BYTES("\0\0\0\0tEXt\0\0\0\0")},
        {FORMAT_SYSTEM, "PNG", BYTES("\x89PNG\r\n\x1a\n"), BYTES("\0")},
        {FORMAT_SYSTEM, "JPEG", BYTES("\xff\xd8"), BYTES("\xff\xe1\0\2")},
        {FORMAT_SYSTEM, "JPEG", BYTES("\xff\xd8"), BYTES("\xff\xd0")},
        {FORMAT_SYSTEM, "JPEG", BYTES("\xff\xd8"), BYTES("\xff")},
        {FORMAT_SYSTEM, "JPEG", BYTES("\xff\xd8"), BYTES("\0")},
        {FORMAT_HDR, NULL, BYTES("#?RADIANCE\n"), BYTES("a=b\n")},
        {FORMAT_HDR, NULL, BYTES("#?RADIANCE\n"), BYTES("a")},
        {FORMAT_TGA, NULL, BYTES(""), BYTES("TRUEVISION-XFILE.\0")},
        // Two attributes of 40 MB. tinyexr accepts headers up to 64 MB.
        {FORMAT_EXR, NULL, BYTES("v/1\1\2\0\0\0a\0b\0\0\0\x80\2"),
         BYTES("\0")},
    };
#undef BYTES
    static const struct date unknown;
    for (size_t n = 0; n < COUNT(files); n++) {
        struct endless e = {
            files[n].start, files[n].pattern, files[n].start_len,
            files[n].pattern_len, 0,
        };
        struct source src = {&e, 1ull << 32, read_endless};
        struct system_info info = {
            .format = files[n].system, .icc = made_up,
        };
        if (files[n].format == FORMAT_SYSTEM) {
            describe_system(&info, &src, &unknown, info_text,
                            sizeof(info_text));
            // The search was given up.
            check_line("Color space   made up", __LINE__);
        } else {
            describe_image(files[n].format, &src, &unknown, info_text,
                           sizeof(info_text));
        }
        check_line("File size     4.00 GB (4294967296 bytes)", __LINE__);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int n = 0; n < 4; n++)
        p[n] = (uint8_t)(v >> (24 - 8 * n));
}

#define PROFILE_SIZE (156 + 2 * 64)

// Each of the two tags has 64 bytes.
static void make_profile(uint8_t profile[PROFILE_SIZE], const char *name,
                         size_t name_len, const char *curve, size_t curve_len)
{
    memset(profile, 0, PROFILE_SIZE);
    profile[8] = 4;
    profile[9] = 0x30;
    memcpy(profile + 16, "RGB ", 4);
    memcpy(profile + 36, "acsp", 4);
    put32(profile + 128, 2);
    memcpy(profile + 132, "desc", 4);
    put32(profile + 136, 156);
    put32(profile + 140, 64);
    memcpy(profile + 144, "rTRC", 4);
    put32(profile + 148, 156 + 64);
    put32(profile + 152, 64);
    memcpy(profile + 156, name, name_len);
    memcpy(profile + 156 + 64, curve, curve_len);
}

// In memory of its exact size, so that reading past the end is seen.
static struct icc parse_profile(const uint8_t *profile, size_t size)
{
    struct icc icc;
    memset(&icc, 0xff, sizeof(icc));
    void *copy = malloc(size);
    if (!CHECK(copy || !size))
        exit(1);
    if (size)
        memcpy(copy, profile, size);
    icc_parse(&icc, copy, size);
    free(copy);
    CHECK(memchr(icc.name, 0, sizeof(icc.name)));
    CHECK(memchr(icc.gamma, 0, sizeof(icc.gamma)));
    CHECK(memchr(icc.space, 0, sizeof(icc.space)));
    return icc;
}

static void test_icc(void)
{
#define TAG(s) s, sizeof(s) - 1
#define DESC TAG("desc\0\0\0\0\0\0\0\5Test")
#define LINEAR TAG("curv\0\0\0\0\0\0\0\0")
    static const struct {
        const char *name;
        size_t name_len;
        const char *curve;
        size_t curve_len;
        const char *want_name, *want_gamma;
    } tags[] = {
        {DESC, LINEAR, "Test", "1 (linear)"},
        // One value: 0x233 / 256.
        {DESC, TAG("curv\0\0\0\0\0\0\0\1\2\x33"), "Test", "2.199"},
        {DESC, TAG("curv\0\0\0\0\0\0\0\3\0\0\x40\0\xff\xff"), "Test",
         "about 2.00 (table of 3)"},
        // The middle says nothing about the exponent here.
        {DESC, TAG("curv\0\0\0\0\0\0\0\2\0\0\xff\xff"), "Test", "table of 2"},
        {DESC, TAG("curv\0\0\0\0\0\0\0\3\0\0\0\0\xff\xff"), "Test",
         "table of 3"},
        {DESC, TAG("curv\0\0\0\0\0\0\0\3\0\0\xff\xff\xff\xff"), "Test",
         "table of 3"},
        {DESC, TAG("curv\0\0\0\0\xff\xff\xff\xff\1\0"), "Test", ""},
        {DESC, TAG("curv\0\0\0\0\x80\0\0\x1a"), "Test", ""},
        {DESC, TAG("para\0\0\0\0\0\0\0\0\0\2\x80\0"), "Test", "2.5"},
        {DESC, TAG("para\0\0\0\0\0\3\0\0\0\2\x66\x66"), "Test",
         "2.4 with linear part"},
        {TAG("desc\0\0\0\0\xff\xff\xff\xffTest"), LINEAR, "Test",
         "1 (linear)"},
        // Cyrillic, U+1F600 and half of such a pair. 5 units at 28.
        {TAG("mluc\0\0\0\0\0\0\0\1\0\0\0\x0c" "enUS\0\0\0\x0a\0\0\0\x1c"
             "\4\x16\xd8\x3d\xde\0\xd8\x3d\0a"), LINEAR,
         ZH "\xf0\x9f\x98\x80?a", "1 (linear)"},
        {TAG("mluc\0\0\0\0\0\0\0\1\0\0\0\x0c" "enUS\xff\xff\xff\xff\0\0\0\x3e"
             "\0a"), LINEAR, "", "1 (linear)"},
        {TAG("mluc\0\0\0\0\0\0\0\1\0\0\0\x0c" "enUS\0\0\0\2\xff\xff\xff\xff"
             "\0a"), LINEAR, "", "1 (linear)"},
        {TAG("mluc\0\0\0\0\0\0\0\0\0\0\0\x0c" "enUS\0\0\0\2\0\0\0\x1c\0a"),
         LINEAR, "", "1 (linear)"},
    };
    uint8_t profile[PROFILE_SIZE];
    for (size_t n = 0; n < COUNT(tags); n++) {
        make_profile(profile, tags[n].name, tags[n].name_len, tags[n].curve,
                     tags[n].curve_len);
        struct icc icc = parse_profile(profile, PROFILE_SIZE);
        CHECK(icc.valid && icc.major == 4 && icc.minor == 3);
        CHECK(!strcmp(icc.space, "RGB "));
        if (!CHECK(!strcmp(icc.name, tags[n].want_name)) ||
            !CHECK(!strcmp(icc.gamma, tags[n].want_gamma)))
            fprintf(stderr, "tags %zu: %s, %s\n", n, icc.name, icc.gamma);

        // Whatever the result is, it must not read outside of the data.
        for (size_t len = 0; len < PROFILE_SIZE; len++) {
            icc = parse_profile(profile, len);
            CHECK(icc.valid == (len >= 132));
        }
        for (size_t i = 0; i < PROFILE_SIZE; i++) {
            profile[i] = ~profile[i];
            parse_profile(profile, PROFILE_SIZE);
            profile[i] = ~profile[i];
        }
    }

    // Tags that are partly behind the end, and a wrong number of them.
    make_profile(profile, DESC, LINEAR);
    static const uint32_t bad[][2] = {
        {0xffffffff, 64}, {156, 0xffffffff}, {PROFILE_SIZE - 63, 64},
        {PROFILE_SIZE, 12}, {156, 11},
    };
    for (size_t n = 0; n < COUNT(bad); n++) {
        put32(profile + 136, bad[n][0]);
        put32(profile + 140, bad[n][1]);
        struct icc icc = parse_profile(profile, PROFILE_SIZE);
        CHECK(icc.valid && !icc.name[0]);
        CHECK(!strcmp(icc.gamma, "1 (linear)"));
    }
    memset(profile + 132, 0, PROFILE_SIZE - 132);
    put32(profile + 128, 0xffffffff);
    struct icc icc = parse_profile(profile, PROFILE_SIZE);
    CHECK(icc.valid && !icc.name[0] && !icc.gamma[0]);
#undef TAG
#undef DESC
#undef LINEAR
}

// Lines that aren't empty, and nothing but valid UTF-8 in them.
static bool is_text(const char *str)
{
    const unsigned char *s = (const unsigned char *)str;
    if (!*s)
        return false;
    for (; *s; s++) {
        int more = *s >= 0xf0 ? 3 : *s >= 0xe0 ? 2 : *s >= 0xc2 ? 1 : 0;
        if (*s < 32 && (*s != '\n' || s[1] == '\n' || !s[1]))
            return false;
        if (*s >= 0x7f && !more)
            return false;
        for (; more; more--) {
            if (*++s >> 6 != 2)
                return false;
        }
    }
    return true;
}

static void test_damaged_info(const char *dir, const char *name)
{
    enum { COUNT_START = 600, COUNT_END = 30 };
    char path[1024];
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    char *data = test_read_file(path, &size);
    if (!CHECK(data && size))
        goto done;
    enum image_format format = image_format(name);
    const char *ext = strrchr(name, '.');
    struct system_info info = {
        .format = !strcmp(ext, ".png") ? "PNG" :
                  !strcmp(ext, ".jpg") ? "JPEG" : "other",
        .icc = {.valid = true},
    };

    for (size_t len = 0; len < size; len++) {
        if (len >= COUNT_START && len + COUNT_END < size)
            continue;
        printf("cut off after %zu:", len);
        fflush(stdout);
        describe(format, &info, data, len);
        printf(" %zu\n", strlen(info_text));
        CHECK(is_text(info_text));
    }
    for (size_t n = 0; n < size && n < COUNT_START; n++) {
        printf("inverted byte %zu:", n);
        fflush(stdout);
        data[n] = ~data[n];
        describe(format, &info, data, size);
        data[n] = ~data[n];
        printf(" %zu\n", strlen(info_text));
        CHECK(is_text(info_text));
    }

done:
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

static bool same(struct rect r, int left, int top, int right, int bottom)
{
    return r.left == left && r.top == top && r.right == right &&
           r.bottom == bottom;
}

static void test_magnifier_layout(void)
{
    struct magnifier m;
    magnifier_layout(&m, 96, 1000, 800, 100, 100, 150, 80);
    CHECK(same(m.back[0].rect, 116, 116, 268, 348));
    CHECK(same(m.back[1].rect, 117, 117, 267, 347));
    CHECK(same(m.pixels, 117, 117, 267, 267));
    CHECK(same(m.text, 117, 267, 267, 347));
    CHECK(same(m.front[0].rect, 186, 117, 187, 267));
    CHECK(same(m.front[1].rect, 117, 186, 267, 187));
    CHECK(same(m.front[8].rect, 99, 99, 102, 102) && !m.front[8].gray);
    CHECK(same(m.front[9].rect, 100, 100, 101, 101) && m.front[9].gray == 1);

    // No space on the right and below, and a window that is too small.
    magnifier_layout(&m, 96, 1000, 800, 990, 790, 150, 80);
    CHECK(m.back[0].rect.left == 822 && m.back[0].rect.top == 542);
    magnifier_layout(&m, 96, 50, 50, 25, 25, 150, 80);
    CHECK(m.back[0].rect.left == 0 && m.back[0].rect.top == 0);
}

// Everything at 192 DPI, where lines are 2 pixels wide.
static void test_magnifier_layout_scaled(void)
{
    static const struct shape want[] = {
        // Back.
        {{232, 232, 536, 696}, 0.6f, 1},
        {{234, 234, 534, 694}, 0.12f, 1},
        // Lines.
        {{372, 234, 374, 534}, 0, 0.7f}, {{234, 372, 534, 374}, 0, 0.7f},
        {{394, 234, 396, 534}, 0, 0.7f}, {{234, 394, 534, 396}, 0, 0.7f},
        {{370, 234, 372, 534}, 1, 0.25f}, {{234, 370, 534, 372}, 1, 0.25f},
        {{396, 234, 398, 534}, 1, 0.25f}, {{234, 396, 534, 398}, 1, 0.25f},
        // Cursor, each black edge before its white rectangle.
        {{198, 198, 203, 203}, 0, 1}, {{199, 199, 202, 202}, 1, 1},
        {{198, 179, 203, 194}, 0, 1}, {{199, 180, 202, 193}, 1, 1},
        {{198, 207, 203, 222}, 0, 1}, {{199, 208, 202, 221}, 1, 1},
        {{179, 198, 194, 203}, 0, 1}, {{180, 199, 193, 202}, 1, 1},
        {{207, 198, 222, 203}, 0, 1}, {{208, 199, 221, 202}, 1, 1},
    };
    struct magnifier m;
    magnifier_layout(&m, 192, 2000, 1600, 200, 200, 300, 160);
    CHECK(same(m.text, 234, 534, 534, 694));
    CHECK(same(m.pixels, 234, 234, 534, 534));
    CHECK(COUNT(want) == COUNT(m.back) + COUNT(m.front));
    for (size_t n = 0; n < COUNT(want); n++) {
        struct shape s = n < 2 ? m.back[n] : m.front[n - 2];
        struct rect r = want[n].rect;
        if (!CHECK(same(s.rect, r.left, r.top, r.right, r.bottom) &&
                   s.gray == want[n].gray && s.alpha == want[n].alpha))
            fprintf(stderr, "shape %zu\n", n);
    }
}

static void test_panel_scaling(void)
{
    static const struct {
        int dpi;
        struct rect cursor[CURSOR_RECTS];
    } cursors[] = {
        {144, {{-1, -1, 2, 2}, {-1, -15, 2, -5}, {-1, 6, 2, 16},
               {-15, -1, -5, 2}, {6, -1, 16, 2}}},
        {192, {{-1, -1, 2, 2}, {-1, -20, 2, -7}, {-1, 8, 2, 21},
               {-20, -1, -7, 2}, {8, -1, 21, 2}}},
    };
    for (size_t n = 0; n < COUNT(cursors); n++) {
        struct rect got[CURSOR_RECTS];
        cursor_rects(cursors[n].dpi, got);
        for (int i = 0; i < CURSOR_RECTS; i++) {
            struct rect r = cursors[n].cursor[i];
            CHECK(same(got[i], r.left, r.top, r.right, r.bottom));
        }
    }

    // DPI, then top and right in a window that is 1000 pixels high.
    static const int bars[][3] = {
        {96, 872, 256}, {144, 808, 512}, {192, 744, 512},
    };
    for (size_t n = 0; n < COUNT(bars); n++) {
        CHECK(same(histogram_rect(bars[n][0], 1000), 0, bars[n][1],
                   bars[n][2], 1000));
    }
}

static void test_magnifier_text(void)
{
    char buf[256];
    struct image *img = image_alloc(4, 5, DEPTH_U8);
    if (!CHECK(img))
        return;
    memset(img->pixels, 0, image_pixel_size(img) * 4 * 5);
    memcpy((uint8_t *)img->pixels + (4 * 4 + 3) * 4,
           (uint8_t[]){255, 128, 0, 51}, 4);
    magnifier_text(buf, sizeof(buf), img, 3, 4);
    CHECK(!strcmp(buf, "X 3  Y 4             \n"
                       "R   255  1           \n"
                       "G   128  0.501961    \n"
                       "B     0  0           \n"
                       "A    51  0.2         "));
    magnifier_text(buf, sizeof(buf), img, -1, 0);
    CHECK(!strcmp(buf, "X -1  Y 0            \nR\nG\nB\nA"));
    image_free(img);

    img = image_alloc(1, 1, DEPTH_F32);
    if (!CHECK(img))
        return;
    // NaN with the sign bit, which printf() may show.
    memcpy(img->pixels,
           (uint32_t[]){0xffc00000, 0x7f800000, 0xff800000, 0x3f800000}, 16);
    magnifier_text(buf, sizeof(buf), img, 0, 0);
    CHECK(!strcmp(buf, "X 0  Y 0             \n"
                       "R     0  nan         \n"
                       "G   255  inf         \n"
                       "B     0  -inf        \n"
                       "A   255  1           "));
    image_free(img);
}

static void test_histogram_text(void)
{
    static struct histogram h;
    char buf[512];
    for (int c = 0; c < 4; c++) {
        h.min[c] = 0;
        h.max[c] = 1;
    }
    h.min[0] = INFINITY; // nothing but NaN
    h.max[0] = -INFINITY;
    h.min[1] = -INFINITY;
    h.max[1] = INFINITY;
    h.min[2] = -0.25f;
    h.max[2] = 1234.5678f;
    h.below[2] = 1;
    h.above[2] = 3;

    struct image *img = image_alloc(2, 2, DEPTH_F16);
    if (!CHECK(img))
        return;
    histogram_text(buf, sizeof(buf), img, &h);
    CHECK(!strcmp(buf, "        min       max      <0      >1\n"
                       "R       nan       nan   0.00%   0.00%\n"
                       "G      -inf       inf   0.00%   0.00%\n"
                       "B     -0.25      1235  25.00%  75.00%\n"
                       "A         0         1   0.00%   0.00%"));
    // Cut off, but still a string.
    histogram_text(buf, 40, img, &h);
    CHECK(strlen(buf) == 39);
    img->depth = DEPTH_U8;
    histogram_text(buf, sizeof(buf), img, &h);
    CHECK(!strncmp(buf, "        min       max\nR       nan       nan\n",
                   44));
    image_free(img);
}

static void test_histogram_heights(void)
{
    static struct histogram h;
    static float v[HIST_BINS][4];
    h.bins[0][0] = 1000; // the ends don't count for the height
    h.bins[0][5] = 10;
    h.bins[0][6] = 5;
    h.bins[1][7] = 1;    // red, green and blue have the same scale
    h.bins[3][8] = 1000; // alpha has its own
    h.bins[3][9] = 1;    // never invisible
    histogram_heights(&h, v);
    CHECK(v[0][0] == 1 && v[5][0] == 1 && v[6][0] == 0.5f);
    CHECK(v[7][1] == 0.1f && v[8][3] == 1 && v[9][3] == 0.01f);
    CHECK(v[10][0] == 0);
}

int main(int argc, char **argv)
{
    bool info = argc == 4 && !strcmp(argv[3], "info");
    if (argc < 2 || (argc > 3 && !info)) {
        fprintf(stderr, "usage: test_core SAMPLES [NAME [info]]\n");
        return 1;
    }
    if (info) {
        limit_cpu_time();
        test_damaged_info(argv[1], argv[2]);
    } else if (argc == 3) {
        test_damaged(argv[1], argv[2]);
    } else {
        limit_cpu_time();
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
        test_info_text();
        test_info_buffer();
        test_info_copy();
        test_info_file();
        test_info_hdr_size();
        test_info_attributes(argv[1]);
        test_info_taken();
        test_info_fill(argv[1]);
        test_info_sof();
        test_info_unsure(argv[1]);
        test_info_gamma(argv[1]);
        test_info_system(argv[1]);
        test_info_endless();
        test_icc();
        test_view_fit();
        test_view_zoom();
        test_view_resize();
        test_view_origin();
        test_view_pixel();
        test_magnifier_layout();
        test_magnifier_layout_scaled();
        test_panel_scaling();
        test_magnifier_text();
        test_histogram_text();
        test_histogram_heights();
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
