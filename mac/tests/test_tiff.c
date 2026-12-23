// Tests of tiff_info.c.
//
//   test_tiff mac/tests/samples tests/info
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

// Counts its reads from 0 for each file.
static bool read_info(const void *data, size_t size, struct tiff_info *info)
{
    struct test_memory memory = {.data = data, .size = size};
    struct source src = test_source(&memory);
    return tiff_info_read(&src, info);
}

static void test_sample(size_t n, const void *data, size_t size)
{
    struct tiff_info info;
    int before = failed;
    CHECK(read_info(data, size, &info));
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
        CHECK(read_info(copy, size + 2000, &info) == counts[n].ok);
        free(copy);
    }
}

// Reads the file with one entry changed: the byte at offset gets a new value.
// Room is added after the file.
static bool read_patched(const uint8_t *data, size_t size, int tag, int offset,
                         uint32_t value, int bytes, struct tiff_info *info)
{
    const size_t room = 300000;
    uint8_t *copy = calloc(1, size + room);
    if (!CHECK(copy))
        return false;
    memcpy(copy, data, size);
    bool found = false;
    for (int n = 0; n < copy[8] && !found; n++) {
        uint8_t *entry = copy + 10 + n * 12;
        found = entry[0] + entry[1] * 256 == tag;
        for (int b = 0; b < bytes && found; b++)
            entry[offset + b] = (uint8_t)(value >> b * 8);
    }
    CHECK(found);
    bool ok = read_info(copy, size + room, info);
    free(copy);
    return ok;
}

// The tags that are only for the file information never cause a refusal, and
// are found even if something else does.
static void test_optional(const char *dir)
{
    enum { TAG = 0, TYPE = 2, COUNTER = 4 };
    char path[1024];
    size_t tiled_size, icc_size;
    snprintf(path, sizeof(path), "%s/lzw_tiled.tif", dir);
    uint8_t *tiled = test_read_file(path, &tiled_size);
    snprintf(path, sizeof(path), "%s/icc_table.tif", dir);
    uint8_t *icc = test_read_file(path, &icc_size);
    struct tiff_info info;
    if (!CHECK(tiled && icc))
        goto done;

    CHECK(read_info(tiled, tiled_size, &info));
    CHECK(info.predictor && info.tiled && !info.icc_pos && !info.icc_size);
    CHECK(info.no_icc);
    // Damaged.
    CHECK(read_patched(tiled, tiled_size, 317, TYPE, 99, 2, &info));
    CHECK(!info.predictor && info.tiled);
    CHECK(read_patched(tiled, tiled_size, 322, COUNTER, 0, 4, &info));
    CHECK(info.predictor && !info.tiled);
    // 323 is the height of a tile. As another tag, it is there twice.
    CHECK(read_patched(tiled, tiled_size, 323, TAG, 317, 2, &info));
    CHECK(!info.predictor && info.tiled);
    CHECK(read_patched(tiled, tiled_size, 323, TAG, 322, 2, &info));
    CHECK(info.predictor && !info.tiled);
    // Needed for decoding.
    CHECK(!read_patched(tiled, tiled_size, 259, TYPE, 99, 2, &info));
    CHECK(info.predictor && info.tiled && info.no_icc);
    // The directory isn't complete.
    CHECK(!read_info(tiled, 60, &info));
    CHECK(!info.no_icc);

    CHECK(read_info(icc, icc_size, &info));
    CHECK(!info.predictor && !info.tiled);
    CHECK(info.icc_size > 128 && info.icc_pos < icc_size &&
          !memcmp(icc + info.icc_pos + 36, "acsp", 4));
    CHECK(!info.no_icc);
    CHECK(read_patched(icc, icc_size, 34675, COUNTER, UINT32_MAX, 4, &info));
    CHECK(!info.icc_pos && !info.icc_size && !info.no_icc);
    CHECK(read_patched(icc, icc_size, 279, TAG, 34675, 2, &info));
    CHECK(!info.icc_pos && !info.icc_size && !info.no_icc);
    CHECK(!read_patched(icc, icc_size, 262, TAG, 256, 2, &info));
    CHECK(info.icc_size > 128);

    // So many bits, formats or extra channels would need too many reads.
    CHECK(read_patched(icc, icc_size, 258, COUNTER, 65535, 4, &info));
    CHECK(!read_patched(icc, icc_size, 258, COUNTER, 65536, 4, &info));

done:
    free(tiled);
    free(icc);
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
        if (read_info(copy, size, &info)) {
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
    if (argc != 3) {
        fprintf(stderr, "usage: test_tiff SAMPLES INFO\n");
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
    CHECK(!read_info("", 0, &info));
    test_optional(argv[2]);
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
