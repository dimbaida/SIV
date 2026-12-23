// Tests of the file information that don't fit into info.txt.
//
//   test_info tests/info TEMP
//       everything except damaged files. TEMP is a folder for files.
//   test_info tests/info TEMP icc.jpg
//       damaged versions of this sample
//
// Ends with the line "passed". With damaged files, the last line shows which
// one it was if it crashes.
#import <Foundation/Foundation.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <zlib.h>

#include "bytes.h"
#include "info.h"
#include "load.h"
#include "profile.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define MAX_PROFILE (16 << 20)

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_info.m:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

static uint8_t *read_sample(const char *dir, const char *name, size_t *size)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    uint8_t *data = test_read_file(path, size);
    if (!CHECK(data))
        fprintf(stderr, "%s\n", path);
    return data;
}

static void write_file(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!CHECK(f))
        return;
    CHECK(fwrite(data, 1, size, f) == size);
    CHECK(!fclose(f));
}

static uint8_t *read_profile(const void *data, size_t data_size, size_t *size)
{
    struct test_memory memory = {.data = data, .size = data_size};
    struct source src = test_source(&memory);
    return profile_read(&src, size);
}

static bool has_profile(const void *data, size_t size)
{
    size_t profile_size;
    void *profile = read_profile(data, size, &profile_size);
    CHECK(!profile == !profile_size);
    free(profile);
    return profile != NULL;
}

// --- Profiles

// make_info.py puts the same profile into the second file, where all of its
// bytes are together and nothing is packed.
static void test_same_profile(const char *dir, const char *name,
                              const char *plain)
{
    size_t size, plain_size, got_size = 0;
    uint8_t *data = read_sample(dir, name, &size);
    uint8_t *other = read_sample(dir, plain, &plain_size);
    if (data && other) {
        // The size is at the start of a profile, and "acsp" follows later.
        const uint8_t *mark = memmem(other, plain_size, "acsp", 4);
        uint8_t *got = read_profile(data, size, &got_size);
        if (!CHECK(got && mark && got_size > 132 &&
                   got_size == be32(mark - 36) &&
                   !memcmp(got, mark - 36, got_size)))
            fprintf(stderr, "%s\n", name);
        free(got);
    }
    free(data);
    free(other);
}

static void test_no_profile(const char *dir)
{
    static const char *const names[] = {
        "plain.png", "plain.jpg", "gamma.png", "cicp.png", "float.tif",
        "srgb.png", "exif.jpg", "anim.gif", "rgb.bmp",
    };
    for (size_t n = 0; n < COUNT(names); n++) {
        size_t size;
        uint8_t *data = read_sample(dir, names[n], &size);
        if (data && !CHECK(!has_profile(data, size)))
            fprintf(stderr, "%s\n", names[n]);
        free(data);
    }
    CHECK(!has_profile("", 0));
}

// A PNG with nothing but a profile that unpacks to size zeros.
static bool packed_profile(size_t size)
{
    uLongf packed = compressBound(size);
    uint8_t *zeros = calloc(1, size), *png = calloc(1, packed + 100);
    bool found = false;
    if (CHECK(zeros && png) &&
        CHECK(compress(png + 19, &packed, zeros, size) == Z_OK)) {
        uint32_t len = (uint32_t)packed + 3;
        memcpy(png, "\x89PNG\r\n\x1a\n", 8);
        for (int n = 0; n < 4; n++)
            png[8 + n] = (uint8_t)(len >> (24 - 8 * n));
        memcpy(png + 12, "iCCPa\0", 7);
        found = has_profile(png, 16 + len + 4);
    }
    free(zeros);
    free(png);
    return found;
}

static void test_parts(const char *dir)
{
    // The number of a part and how many there are. They are in the order 3, 1,
    // 2 in the file.
    static const struct {
        uint8_t numbers[3][2];
        bool ok;
    } cases[] = {
        {{{3, 3}, {1, 3}, {2, 3}}, true},
        {{{3, 4}, {1, 4}, {2, 4}}, false}, // one is missing
        {{{3, 3}, {1, 3}, {1, 3}}, false}, // one is there twice
        {{{3, 3}, {1, 3}, {2, 4}}, false},
        {{{3, 3}, {0, 3}, {2, 3}}, false},
        {{{3, 2}, {1, 2}, {2, 2}}, false},
    };
    size_t size;
    uint8_t *data = read_sample(dir, "icc_parts.jpg", &size);
    for (size_t n = 0; data && n < COUNT(cases); n++) {
        uint8_t *p = data;
        for (int part = 0; part < 3; part++) {
            p = memmem(p, size - (p - data), "ICC_PROFILE", 12);
            if (!CHECK(p))
                break;
            memcpy(p + 12, cases[n].numbers[part], 2);
            p += 14;
        }
        if (!CHECK(has_profile(data, size) == cases[n].ok))
            fprintf(stderr, "parts %zu\n", n);
    }
    free(data);
}

// Bytes between the segments don't hide the profile. More of them than one read
// returns, and than there can be reads.
static void test_fill(const char *dir)
{
    static const size_t counts[] = {1, 4095, 4096, 5000, 1000000};
    size_t size;
    uint8_t *data = read_sample(dir, "icc.jpg", &size);
    for (size_t n = 0; data && n < 2 * COUNT(counts); n++) {
        size_t count = counts[n / 2];
        uint8_t *longer = malloc(size + count);
        if (!CHECK(longer))
            break;
        memcpy(longer, data, 2);
        memset(longer + 2, n % 2 ? 0xff : 0, count);
        memcpy(longer + 2 + count, data + 2, size - 2);
        if (!CHECK(has_profile(longer, size + count)))
            fprintf(stderr, "%zu bytes\n", count);
        free(longer);
    }
    free(data);
}

// --- Text

static bool has_line(NSString *text, const char *line)
{
    return [[text componentsSeparatedByString:@"\n"] containsObject:@(line)];
}

static void test_files(const char *dir, const char *temp)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/x.png", temp);
    CHECK(!mkdir(path, 0777));
    CHECK([info_read(@(path)) isEqual:@"Error         Is a directory"]);
    snprintf(path, sizeof(path), "%s/missing.png", temp);
    CHECK([info_read(@(path)) isEqual:
           @"Error         No such file or directory"]);
    static const char *const pipes[] = {"pipe.png", "pipe.exr"};
    for (size_t n = 0; n < COUNT(pipes); n++) {
        snprintf(path, sizeof(path), "%s/%s", temp, pipes[n]);
        CHECK(!mkfifo(path, 0666));
        alarm(60); // ends the test if this waits for something to read
        CHECK([info_read(@(path)) isEqual:@"Error         not a regular file"]);
        alarm(0);
    }

    snprintf(path, sizeof(path), "%s/empty.png", temp);
    write_file(path, "", 0);
    NSString *text = info_read(@(path));
    CHECK(has_line(text, "Format        not recognized"));
    CHECK(has_line(text, "File size     0 bytes"));

    // The date is that of the file, in local time.
    struct timeval times[2] = {{1577934245, 0}, {1577934245, 0}};
    setenv("TZ", "UTC-2", 1);
    tzset();
    CHECK(!utimes(path, times));
    CHECK(has_line(info_read(@(path)),
                   "Modified      2020-01-02 05:04:05"));

    // The content counts, and any name works.
    size_t size;
    uint8_t *data = read_sample(dir, "exif.jpg", &size);
    snprintf(path, sizeof(path), "%s/Їжак.PNG", temp);
    if (data)
        write_file(path, data, size);
    CHECK(has_line(info_read(@(path)), "Format        JPEG"));
    free(data);
}

// A TIFF directory is the only place in a file of several GB that is read.
static void test_large(const char *dir, const char *temp)
{
    char path[1024];
    size_t size;
    uint8_t *data = read_sample(dir, "icc_table.tif", &size);
    snprintf(path, sizeof(path), "%s/large.tif", temp);
    if (data)
        write_file(path, data, size);
    // The rest takes no space on the disk.
    CHECK(!truncate(path, 3ll << 30));
    alarm(60);
    NSString *text = info_read(@(path));
    alarm(0);
    CHECK(has_line(text, "File size     3.00 GB (3221225472 bytes)"));
    CHECK(has_line(text, "Resolution    4x3, aspect 4:3 = 1.333"));
    CHECK(has_line(text, "Color space   Test Table Profile"));
    unlink(path);
    free(data);
}

// Changes exif.jpg: the bytes at offset after the start of a tag.
static NSString *read_patched(const char *dir, const char *temp, int tag,
                              int offset, const void *bytes, size_t count)
{
    char path[1024];
    size_t size;
    uint8_t *data = read_sample(dir, "exif.jpg", &size);
    if (!data)
        return nil;
    // Followed by the type and the count, of which the upper bytes are 0.
    uint8_t *p = data;
    const uint8_t *end = data + size - 12;
    while (p < end && (le16(p) != (uint32_t)tag || p[3] || p[2] > 7 ||
                       le16(p + 6)))
        p++;
    if (CHECK(p < end))
        memcpy(p + offset, bytes, count);
    snprintf(path, sizeof(path), "%s/patched.jpg", temp);
    write_file(path, data, size);
    free(data);
    return info_read(@(path));
}

// ImageIO claims 300 or 72 DPI for some of these.
static void test_density(const char *dir, const char *temp)
{
    static const struct {
        int tag, offset;
        uint8_t byte;
        const char *line; // NULL if there is none
    } cases[] = {
        {296, 8, 2, "Density       300x300 DPI"},
        {296, 8, 3, "Density       762x762 DPI"},
        {296, 8, 1, NULL},
        {296, 8, 9, NULL},
        // Another tag, so that this one is missing.
        {296, 0, 0x29, "Density       300x300 DPI"},
        {283, 0, 0x1c, NULL},
        {282, 0, 0x19, NULL},
    };
    for (size_t n = 0; n < COUNT(cases); n++) {
        NSString *text = read_patched(dir, temp, cases[n].tag,
                                      cases[n].offset, &cases[n].byte, 1);
        CHECK(has_line(text, "Camera        Test Camera"));
        if (!CHECK(cases[n].line ? has_line(text, cases[n].line) :
                                   ![text containsString:@"Density"]))
            fprintf(stderr, "case %zu:\n%s\n", n, text.UTF8String);
    }
}

// The density of a JFIF segment, in pixels per inch or centimeter.
static void test_jfif(const char *dir, const char *temp)
{
    static const struct {
        uint8_t unit, x, y;
        const char *line;
    } cases[] = {
        {1, 200, 100, "Density       200x100 DPI"},
        {2, 118, 100, "Density       299.7x254 DPI"},
        {0, 200, 200, NULL},
        {1, 0, 200, NULL},
    };
    char path[1024];
    size_t size;
    uint8_t *data = read_sample(dir, "plain.jpg", &size);
    snprintf(path, sizeof(path), "%s/jfif.jpg", temp);
    for (size_t n = 0; data && n < COUNT(cases); n++) {
        data[13] = cases[n].unit;
        memcpy(data + 14, (uint8_t[]){0, cases[n].x, 0, cases[n].y}, 4);
        write_file(path, data, size);
        NSString *text = info_read(@(path));
        if (!CHECK(cases[n].line ? has_line(text, cases[n].line) :
                                   ![text containsString:@"Density"]))
            fprintf(stderr, "case %zu:\n%s\n", n, text.UTF8String);
    }
    free(data);
}

// A profile that is there but can't be read isn't the same as none.
static void test_damaged_profile(const char *dir, const char *temp)
{
    static const struct {
        const char *name, *find; // the byte at offset from here is changed
        size_t find_len;
        int offset;
    } cases[] = {
        {"icc_v2.png", "iCCP", 4, 100}, // the checksum in it is wrong
        {"icc_v2.png", "iCCP", 4, 9},   // unknown compression
        {"icc_parts.jpg", "ICC_PROFILE", 12, 13}, // the number of parts
        {"icc.jpg", "acsp", 4, 0},
        {"icc_table.tif", "acsp", 4, 0},
        {"icc_table.tif", "\x73\x87\x07", 3, 2}, // the type of the tag
    };
    char path[1024];
    snprintf(path, sizeof(path), "%s/damaged", temp);
    for (size_t n = 0; n < COUNT(cases); n++) {
        size_t size;
        uint8_t *data = read_sample(dir, cases[n].name, &size);
        uint8_t *p = data ? memmem(data, size, cases[n].find,
                                   cases[n].find_len) : NULL;
        if (CHECK(p)) {
            p[cases[n].offset] ^= 0x40;
            write_file(path, data, size);
            NSString *text = info_read(@(path));
            if (!CHECK(has_line(text, "Color space   unknown, shown as sRGB") &&
                       ![text containsString:@"Gamma"]))
                fprintf(stderr, "case %zu:\n%s\n", n, text.UTF8String);
        }
        free(data);
    }
}

// A segment that is too short for the number of the part doesn't hide a
// profile. If there is no other, it isn't known whether there was one.
static void test_short_part(const char *dir, const char *temp)
{
    static const struct {
        const char *name, *line;
        bool has_profile;
    } cases[] = {
        {"icc.jpg", "Color space   Test Profile v2", true},
        {"plain.jpg", "Color space   unknown, shown as sRGB", false},
    };
    char path[1024];
    snprintf(path, sizeof(path), "%s/short.jpg", temp);
    for (size_t n = 0; n < 2 * COUNT(cases); n++) {
        // The name with its 0, and nothing or one byte after it.
        uint8_t segment[] = "\xff\xe2\0\0ICC_PROFILE\0\1";
        size_t size, len = 12 + n % 2;
        uint8_t *data = read_sample(dir, cases[n / 2].name, &size);
        uint8_t *longer = malloc(size + 4 + len);
        if (data && CHECK(longer)) {
            segment[3] = (uint8_t)(2 + len);
            memcpy(longer, data, 2);
            memcpy(longer + 2, segment, 4 + len);
            memcpy(longer + 6 + len, data + 2, size - 2);
            size += 4 + len;
            CHECK(has_profile(longer, size) == cases[n / 2].has_profile);
            write_file(path, longer, size);
            NSString *text = info_read(@(path));
            if (!CHECK(has_line(text, cases[n / 2].line)))
                fprintf(stderr, "case %zu:\n%s\n", n, text.UTF8String);
        }
        free(longer);
        free(data);
    }
}

// A PNG with the text chunk "Software". The checksum isn't checked.
static void test_software(const char *dir, const char *temp)
{
    static const char start[] = "Software";
    char path[1024];
    size_t size, at = 33, len = sizeof(start) + 400;
    uint8_t *data = read_sample(dir, "plain.png", &size);
    uint8_t *longer = calloc(1, size + len + 12);
    if (data && CHECK(longer)) {
        uint8_t *p = longer + at;
        memcpy(longer, data, at);
        p[2] = (uint8_t)(len >> 8);
        p[3] = (uint8_t)len;
        memcpy(p + 4, "tEXt", 4);
        memcpy(p + 8, start, sizeof(start));
        // An odd number of bytes, then only characters of two bytes each.
        memset(p + 8 + sizeof(start), 'x', 1);
        memset(p + 9 + sizeof(start), 0xe9, 399);
        uint32_t crc = (uint32_t)crc32(0, p + 4, (uInt)len + 4);
        for (int n = 0; n < 4; n++)
            p[8 + len + n] = (uint8_t)(crc >> (24 - 8 * n));
        memcpy(p + 12 + len, data + at, size - at);
        snprintf(path, sizeof(path), "%s/software.png", temp);
        write_file(path, longer, size + len + 12);
        NSString *text = info_read(@(path));
        // Cut off without half a character, which would become "?".
        if (!CHECK([text containsString:@"\nSoftware      xéé"] &&
                   ![text containsString:@"?"]))
            fprintf(stderr, "%s\n", text.UTF8String);
    }
    free(data);
    free(longer);
}

// --- Damaged files

// data is copied to memory of its exact size, so that reading past the end is
// seen.
static void check_damaged(const uint8_t *data, size_t size, const char *path)
{
    uint8_t *copy = malloc(size);
    if (!CHECK(copy))
        return;
    memcpy(copy, data, size);
    has_profile(copy, size);
    free(copy);
    write_file(path, data, size);
    @autoreleasepool {
        CHECK([info_read(@(path)) hasPrefix:@"Format        "]);
    }
}

// The same ones as in test_damaged_info() in tests/test_core.c.
static void test_damaged(const char *dir, const char *temp, const char *name)
{
    char path[1024];
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", temp, name);
    uint8_t *data = read_sample(dir, name, &size);
    if (!data)
        return;
    for (size_t len = 0; len < size; len++) {
        if (len > 600 && len + 30 < size)
            continue;
        printf("cut off after %zu:", len);
        fflush(stdout);
        check_damaged(data, len, path);
        printf(" ok\n");
    }
    for (size_t n = 0; n < size && n < 600; n++) {
        printf("changed at %zu:", n);
        fflush(stdout);
        data[n] ^= 0xff;
        check_damaged(data, size, path);
        data[n] ^= 0xff;
        printf(" ok\n");
    }
    unlink(path);
    free(data);
}

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "usage: test_info INFO TEMP [NAME]\n");
        return 1;
    }
    const char *dir = argv[1], *temp = argv[2];
    @autoreleasepool {
        if (argc == 4) {
            test_damaged(dir, temp, argv[3]);
        } else {
            test_same_profile(dir, "icc_v2.png", "icc.jpg");
            test_same_profile(dir, "icc.jpg", "icc.jpg");
            test_same_profile(dir, "icc_table.tif", "icc_table.tif");
            test_same_profile(dir, "icc_parts.jpg", "icc_table.tif");
            test_no_profile(dir);
            CHECK(packed_profile(MAX_PROFILE));
            CHECK(!packed_profile(MAX_PROFILE + 1));
            test_parts(dir);
            test_fill(dir);
            test_files(dir, temp);
            test_large(dir, temp);
            test_density(dir, temp);
            test_jfif(dir, temp);
            test_damaged_profile(dir, temp);
            test_short_part(dir, temp);
            test_software(dir, temp);
        }
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
