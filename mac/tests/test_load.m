// Tests of loading images that don't fit into expected.txt.
//
//   test_load mac/tests/samples tests/samples TEMP
//       everything except damaged files. TEMP is a folder for files.
//   test_load mac/tests/samples rgb8.png
//       this sample cut off after each length, and a PNG also with each byte
//       changed
//
// Ends with the line "passed". With damaged files, the last line shows which
// one it was if it crashes.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decode.h"
#include "decode_imageio.h"
#include "image_load.h"
#include "load.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_load.m:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

static struct image *load_sample(const char *dir, const char *name,
                                 const char **note)
{
    char path[1024], err[256] = "";
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    struct image *img = image_load(path, note, err, sizeof(err));
    if (!CHECK(img))
        fprintf(stderr, "%s: %s\n", path, err);
    return img;
}

static bool same_pixels(const struct image *a, const struct image *b)
{
    return a && b && a->w == b->w && a->h == b->h && a->depth == b->depth &&
           !memcmp(a->pixels, b->pixels,
                   (size_t)a->w * a->h * image_pixel_size(a));
}

// Only some files are not exactly as stored. This has to be in the label.
static void test_notes(const char *dir)
{
    static const struct {
        const char *name, *note;
    } notes[] = {
        {"cmyk.tif", "converted to RGB"}, {"lab.tif", "converted to RGB"},
        {"extra2_alpha.tif", "more channels not shown"},
    };
    size_t count = 0;
    DIR *d = opendir(dir);
    if (!CHECK(d))
        return;
    for (struct dirent *entry; (entry = readdir(d));) {
        const char *name = entry->d_name, *want = NULL, *note = "none yet";
        if (name[0] == '.')
            continue;
        for (size_t n = 0; n < COUNT(notes); n++) {
            if (!strcmp(name, notes[n].name))
                want = notes[n].note;
        }
        // Whether it has to be an error is in expected.txt.
        char path[1024], err[256];
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        struct image *img = image_load(path, &note, err, sizeof(err));
        if (!img)
            continue;
        if (!CHECK(want ? note && !strcmp(note, want) : !note))
            fprintf(stderr, "%s\n", name);
        count += want != NULL;
        if (want && !strcmp(want, "converted to RGB")) {
            const uint8_t *p = img->pixels;
            bool opaque = true, different = false;
            CHECK(img->w == 7 && img->h == 5 && img->depth == DEPTH_U8);
            for (int n = 0; n < 7 * 5; n++) {
                opaque &= p[n * 4 + 3] == 255;
                different |= memcmp(p, p + n * 4, 3) != 0;
            }
            CHECK(opaque);
            CHECK(different);
        }
        image_free(img);
    }
    closedir(d);
    CHECK(count == COUNT(notes));
}

static bool is_color(const struct image *img, int x, int y,
                     const int want[3])
{
    int i[4];
    float f[4];
    image_get_pixel(img, x, y, i, f);
    return abs(i[0] - want[0]) <= 2 && abs(i[1] - want[1]) <= 2 &&
           abs(i[2] - want[2]) <= 2 && i[3] == 255;
}

static void test_jpg(const char *dir)
{
    static const int left[3] = {200, 40, 90}, right[3] = {30, 120, 220};
    const char *note;
    struct image *flat = load_sample(dir, "flat.jpg", &note);
    struct image *turned = load_sample(dir, "flat_rot6.jpg", &note);
    if (flat && CHECK(flat->w == 16 && flat->h == 8 &&
                      flat->depth == DEPTH_U8)) {
        bool same = true;
        for (int n = 0; n < 16 * 8; n++)
            same &= is_color(flat, n % 16, n / 16, n % 16 < 8 ? left : right);
        CHECK(same);
    }
    // The left side is at the top.
    if (turned && CHECK(turned->w == 8 && turned->h == 16 &&
                        turned->depth == DEPTH_U8)) {
        bool same = true;
        for (int n = 0; n < 16 * 8; n++)
            same &= is_color(turned, n % 8, n / 8, n / 8 < 8 ? left : right);
        CHECK(same);
    }
    image_free(flat);
    image_free(turned);
}

static void write_file(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!CHECK(f))
        return;
    CHECK(fwrite(data, 1, size, f) == size);
    CHECK(!fclose(f));
}

static void check_error(const char *path, const char *want)
{
    char err[256] = "";
    const char *note;
    struct image *img = image_load(path, &note, err, sizeof(err));
    CHECK(!img);
    if (!CHECK(!strcmp(err, want)))
        fprintf(stderr, "%s: %s\n", path, err);
    image_free(img);
}

static void test_errors(const char *temp)
{
    static const char text[] = "This is a text file, not an image.\n";
    char path[1024];
    snprintf(path, sizeof(path), "%s/empty.png", temp);
    write_file(path, "", 0);
    check_error(path, "not a supported image");
    snprintf(path, sizeof(path), "%s/text.png", temp);
    write_file(path, text, strlen(text));
    check_error(path, "not a supported image");
    snprintf(path, sizeof(path), "%s/missing.png", temp);
    check_error(path, strerror(ENOENT));
    snprintf(path, sizeof(path), "%s/missing.exr", temp);
    check_error(path, strerror(ENOENT));
    snprintf(path, sizeof(path), "%s/x.png", temp);
    CHECK(!mkdir(path, 0777));
    check_error(path, strerror(EISDIR));
    snprintf(path, sizeof(path), "%s/pipe.png", temp);
    CHECK(!mkfifo(path, 0666));
    alarm(60); // ends the test if this waits for something to read
    check_error(path, "not a regular file");
    alarm(0);
}

// Complete except for the pixels, which must not be needed for this.
static void test_too_large(void)
{
    static const uint8_t png[] =
        "\x89PNG\r\n\x1a\n"
        "\0\0\0\rIHDR\0\0\x40\x01\0\0\0\x01\x08\0\0\0\0\xec\x36\x82\xba"
        "\0\0\0\0IDAT\x35\xaf\x06\x1e"
        "\0\0\0\0IEND\xae\x42\x60\x82";
    char err[256] = "";
    const char *note;
    struct image *img = decode_imageio(png, sizeof(png) - 1, &note, err,
                                       sizeof(err));
    CHECK(!img);
    if (!CHECK(!strcmp(err, "16385x1 is too large, the limit is 16384x16384")))
        fprintf(stderr, "%s\n", err);
    image_free(img);
}

// The content counts, not the extension or what follows the image.
static void test_unusual_files(const char *dir, const char *temp)
{
    char path[1024], err[256] = "";
    const char *note;
    size_t size;
    struct image *want = load_sample(dir, "rgb8.png", &note);
    snprintf(path, sizeof(path), "%s/rgb8.png", dir);
    char *data = test_read_file(path, &size);
    char *longer = calloc(1, size + 100);
    if (!CHECK(want && data && longer))
        goto done;
    memcpy(longer, data, size);

    static const char *const names[] = {
        "longer.png", "png.jpg", "Їжак.PNG",
    };
    for (size_t n = 0; n < COUNT(names); n++) {
        snprintf(path, sizeof(path), "%s/%s", temp, names[n]);
        write_file(path, longer, n ? size : size + 100);
        struct image *img = image_load(path, &note, err, sizeof(err));
        if (!CHECK(same_pixels(img, want)))
            fprintf(stderr, "%s: %s\n", path, err);
        image_free(img);
    }

done:
    free(longer);
    free(data);
    image_free(want);
}

// ImageIO can read these, but with other values than core/.
static void test_wrong_extension(const char *dir, const char *temp)
{
    static const char *const names[] = {"exr_zip.exr", "hdr_rgbe.hdr"};
    for (size_t n = 0; n < COUNT(names); n++) {
        char path[1024];
        size_t size;
        snprintf(path, sizeof(path), "%s/%s", dir, names[n]);
        void *data = test_read_file(path, &size);
        if (!CHECK(data))
            continue;
        snprintf(path, sizeof(path), "%s/%s.png", temp, names[n]);
        write_file(path, data, size);
        check_error(path, "not a supported image");
        free(data);
    }
}

// The same as when core/ is called directly, which has tests of its own.
static void test_core_formats(const char *dir)
{
    static const char *const names[] = {
        "exr_zip.exr", "UPPER.EXR", "hdr_rgbe.hdr", "tga_rgba_rle.tga",
        "bad_text.exr",
    };
    for (size_t n = 0; n < COUNT(names); n++) {
        char path[1024], want_err[256] = "", err[256] = "";
        const char *note = "none yet";
        size_t size;
        snprintf(path, sizeof(path), "%s/%s", dir, names[n]);
        void *data = test_read_file(path, &size);
        if (!CHECK(data))
            continue;
        struct image *want = decode_image(image_format(path), data, size, 4,
                                          want_err, sizeof(want_err));
        struct image *img = image_load(path, &note, err, sizeof(err));
        bool ok = want ? same_pixels(img, want) : !img && err[0];
        if (!CHECK(ok && !strcmp(err, want_err) && !note))
            fprintf(stderr, "%s: %s\n", path, err);
        image_free(img);
        image_free(want);
        free(data);
    }
}

static void test_cut_off(const char *dir, const char *name)
{
    char path[1024];
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    char *data = test_read_file(path, &size);
    if (!CHECK(data && size > 12)) {
        fprintf(stderr, "%s\n", path);
        free(data);
        return;
    }
    bool png = strstr(name, ".png");

    // Each one gets memory of its exact size, so that reading past the end is
    // seen.
    for (size_t len = 0; len < size; len++) {
        char err[256] = "";
        const char *note;
        char *copy = malloc(len);
        if (!CHECK(copy))
            break;
        memcpy(copy, data, len);
        printf("cut off after %zu:", len);
        fflush(stdout);
        struct image *img = decode_imageio(copy, len, &note, err,
                                           sizeof(err));
        free(copy);
        if (img) {
            printf(" %dx%d\n", img->w, img->h);
            // The last 12 bytes of a PNG hold no pixels.
            CHECK(!png || len > size - 13);
            CHECK(img->w > 0 && img->w <= 16 && img->h > 0 && img->h <= 16);
            int i[4];
            float f[4];
            image_get_pixel(img, 0, 0, i, f);
            image_get_pixel(img, img->w - 1, img->h - 1, i, f);
        } else {
            printf(" error: %s\n", err);
            CHECK(err[0]);
        }
        image_free(img);
    }
    free(data);
}

// A changed byte is noticed, or it has nothing to do with the pixels. Except for
// the name of a tRNS chunk: without it, all other chunks are still right.
static void test_damaged_png(const char *dir, const char *name)
{
    char path[1024], err[256] = "";
    const char *note;
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    char *data = test_read_file(path, &size);
    if (!CHECK(data))
        return;
    struct image *want = decode_imageio(data, size, &note, err, sizeof(err));
    const char *trns = memmem(data, size, "tRNS", 4);
    int errors = 0;
    for (size_t n = 0; n < size; n++) {
        if (trns && data + n >= trns && data + n < trns + 4)
            continue;
        printf("changed at %zu:", n);
        fflush(stdout);
        data[n] ^= 1;
        struct image *img = decode_imageio(data, size, &note, err,
                                           sizeof(err));
        data[n] ^= 1;
        printf(" %s\n", img ? "same pixels" : err);
        errors += !img;
        CHECK(!img || same_pixels(img, want));
        image_free(img);
    }
    CHECK(errors > 60);
    image_free(want);
    free(data);
}

int main(int argc, char **argv)
{
    if (argc == 3) {
        test_cut_off(argv[1], argv[2]);
        if (strstr(argv[2], ".png"))
            test_damaged_png(argv[1], argv[2]);
    } else if (argc == 4) {
        test_notes(argv[1]);
        test_jpg(argv[1]);
        test_errors(argv[3]);
        test_too_large();
        test_unusual_files(argv[1], argv[3]);
        test_wrong_extension(argv[2], argv[3]);
        test_core_formats(argv[2]);
    } else {
        fprintf(stderr, "usage: test_load SAMPLES NAME\n"
                        "       test_load SAMPLES CORE_SAMPLES TEMP\n");
        return 1;
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
