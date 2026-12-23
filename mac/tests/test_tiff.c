// Tests of tiff_info.c.
//
//   test_tiff mac/tests/samples
//
// Ends with the line "passed".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "load.h"
#include "tiff_info.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define CHANGED_FILES 20000

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_tiff.c:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

// Every kind of directory: both byte orders, BigTIFF, with palette and planes.
static const struct {
    const char *name;
    int bits, samples, photometric, sample_format;
    bool separate, has_alpha, alpha_first;
    int colors;
} files[] = {
    {"u8_straight.tif", 8, 4, 2, 1, false, true, true, 0},
    {"u16_be.tif", 16, 3, 2, 1, false, false, false, 0},
    {"f32_premul.tif", 32, 4, 2, 3, false, true, true, 0},
    {"signed.tif", 8, 3, 2, 2, false, false, false, 0},
    {"white0_alpha.tif", 8, 2, 0, 1, false, true, true, 0},
    {"planar_rgb.tif", 8, 3, 2, 1, true, false, false, 0},
    {"planar_rgba.tif", 8, 4, 2, 1, true, true, true, 0},
    {"cmyk.tif", 8, 4, 5, 1, false, false, false, 0},
    {"palette257.tif", 4, 1, 3, 1, false, false, false, 16},
    {"palette_big.tif", 4, 1, 3, 1, false, false, false, 16},
    {"extra2_alpha.tif", 8, 5, 2, 1, false, true, true, 0},
    {"extra2_second.tif", 8, 5, 2, 1, false, true, false, 0},
    {"extra_empty.tif", 8, 3, 2, 1, false, false, false, 0},
    {"rgb_colormap.tif", 8, 3, 2, 1, false, false, false, 0},
};

static void test_sample(size_t n, const void *data, size_t size)
{
    struct tiff_info info;
    int before = failed;
    CHECK(tiff_info_read(data, size, &info));
    CHECK(info.w == 7 && info.h == 5);
    CHECK(info.bits == files[n].bits);
    CHECK(info.samples == files[n].samples);
    CHECK(info.photometric == files[n].photometric);
    CHECK(info.sample_format == files[n].sample_format);
    CHECK(info.separate == files[n].separate);
    CHECK(info.has_alpha == files[n].has_alpha);
    CHECK(info.alpha_first == files[n].alpha_first);
    CHECK(info.colors == files[n].colors);
    // The first color, and the red of the second one.
    CHECK(!info.colors ||
          (info.palette[0][0] == 0xaeae && info.palette[1][0] == 0x5959 &&
           info.palette[2][0] == 0x2f2f && info.palette[0][1] == 79 * 257));
    if (failed > before)
        fprintf(stderr, "%s\n", files[n].name);
}

// Counts that are only caught if they are checked before they are multiplied,
// or before the palette is filled. data is palette_big.tif.
static void test_counts(const uint8_t *data, size_t size)
{
    static const struct {
        int tag;
        uint64_t count;
        bool ok;
    } counts[] = {
        {320, 48, true}, {320, 3 * 257, false}, {320, 0, false},
        {320, UINT64_MAX / 3 * 3, false}, {258, 0x8000000000000001, false},
    };
    for (size_t n = 0; n < COUNT(counts); n++) {
        // Room for a palette that is too large.
        uint8_t *copy = calloc(1, size + 2000);
        if (!CHECK(copy))
            return;
        memcpy(copy, data, size);
        bool found = false;
        for (size_t pos = 24; pos + 20 <= size && !found; pos += 20) {
            found = copy[pos] + copy[pos + 1] * 256 == counts[n].tag;
            for (int b = 0; b < 8 && found; b++)
                copy[pos + 4 + b] = (uint8_t)(counts[n].count >> b * 8);
        }
        struct tiff_info info;
        CHECK(found);
        CHECK(tiff_info_read(copy, size + 2000, &info) == counts[n].ok);
        free(copy);
    }
}

// Always the same numbers, so that a failure can be repeated.
static uint32_t next_random(void)
{
    static uint32_t state = 1;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Changes some bytes of the header and the directory. Large and small numbers
// are more likely than others to be a problem.
static void change(uint8_t *data, size_t size)
{
    static const uint8_t bytes[] = {0, 1, 2, 3, 4, 16, 0x7f, 0x80, 0xff};
    size_t end = size < 300 ? size : 300;
    for (uint32_t left = 1 + next_random() % 6; left > 0; left--) {
        size_t pos = next_random() % end, len = 1u << next_random() % 4;
        uint32_t kind = next_random() % 3;
        uint8_t same = bytes[next_random() % COUNT(bytes)];
        for (size_t n = pos; n < end && n < pos + len; n++) {
            data[n] = kind == 0 ? (uint8_t)next_random() :
                      kind == 1 ? same : (uint8_t)(data[n] + same);
        }
    }
}

// Each file gets memory of its exact size, so that reading past the end is
// seen.
static void test_changed(uint8_t *const *data, const size_t *sizes)
{
    int readable = 0;
    for (int n = 0; n < CHANGED_FILES; n++) {
        size_t file = n % COUNT(files), size = sizes[file];
        if (next_random() % 4 == 0)
            size = 1 + next_random() % size;
        uint8_t *copy = malloc(size);
        if (!CHECK(copy))
            return;
        memcpy(copy, data[file], size);
        change(copy, size);
        struct tiff_info info;
        if (tiff_info_read(copy, size, &info)) {
            readable++;
            if (!CHECK(info.samples >= 1 && info.bits >= 0 &&
                       info.colors >= 0 && info.colors <= 256))
                fprintf(stderr, "changed file %d\n", n);
        }
        free(copy);
    }
    // Both results have to be common, or this tests little.
    CHECK(readable > CHANGED_FILES / 10);
    CHECK(readable < CHANGED_FILES * 9 / 10);
    printf("%d changed directories, %d readable\n", CHANGED_FILES, readable);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_tiff SAMPLES\n");
        return 1;
    }
    uint8_t *data[COUNT(files)];
    size_t sizes[COUNT(files)];
    for (size_t n = 0; n < COUNT(files); n++) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", argv[1], files[n].name);
        data[n] = test_read_file(path, &sizes[n]);
        if (!CHECK(data[n] && sizes[n])) {
            fprintf(stderr, "%s\n", path);
            return 1;
        }
        test_sample(n, data[n], sizes[n]);
        if (!strcmp(files[n].name, "palette_big.tif"))
            test_counts(data[n], sizes[n]);
    }
    struct tiff_info info;
    CHECK(!tiff_info_read("", 0, &info));
    test_changed(data, sizes);
    for (size_t n = 0; n < COUNT(files); n++)
        free(data[n]);

    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
