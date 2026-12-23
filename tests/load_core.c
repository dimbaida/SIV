// Runs the code in core/.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode.h"
#include "load.h"

void *test_read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *data = NULL;
    long len = -1;
    if (!fseek(f, 0, SEEK_END))
        len = ftell(f);
    if (len >= 0 && !fseek(f, 0, SEEK_SET))
        data = malloc((size_t)len + 1);
    if (data && fread(data, 1, len, f) != (size_t)len) {
        free(data);
        data = NULL;
    }
    fclose(f);
    *size = data ? (size_t)len : 0;
    return data;
}

struct image *test_load(const char *path, char *err, size_t err_len)
{
    size_t size;
    void *data = test_read_file(path, &size);
    if (!data) {
        snprintf(err, err_len, "can't read the file");
        return NULL;
    }
    // More than one thread, like in the apps.
    struct image *img = decode_image(image_format(path), data, size, 4, err,
                                     err_len);
    free(data);
    return img;
}

void test_count_read(int *reads)
{
    // The largest header that tinyexr accepts needs 16384.
    if (++*reads > 20000) {
        printf("too many reads\n");
        exit(1);
    }
}

static bool read_memory(void *user, uint64_t pos, void *dst, size_t len)
{
    struct test_memory *memory = user;
    test_count_read(&memory->reads);
    if (pos > memory->size || len > memory->size - pos)
        return false;
    memcpy(dst, (const char *)memory->data + pos, len);
    return true;
}

struct source test_source(struct test_memory *memory)
{
    return (struct source){memory, memory->size, read_memory};
}

void test_info(const char *path, char *buf, size_t len)
{
    enum image_format format = image_format(path);
    if (format == FORMAT_NONE || format == FORMAT_SYSTEM) {
        snprintf(buf, len, "not available");
        return;
    }
    struct test_memory memory = {0};
    void *data = test_read_file(path, &memory.size);
    if (!data) {
        describe_error("can't read the file", buf, len);
        return;
    }
    memory.data = data;
    struct source src = test_source(&memory);
    struct date unknown = {0};
    describe_image(format, &src, &unknown, buf, len);
    free(data);
}

// Two parts, like two threads of an app.
bool test_histogram(struct histogram *hist, const struct image *img)
{
    struct hist_part *even = hist_part_create(img);
    struct hist_part *odd = hist_part_create(img);
    bool ok = even && odd;
    if (ok) {
        for (int band = 0; band < hist_bands(img); band++)
            hist_part_count(band % 2 ? odd : even, img, band);
        hist_part_merge(even, odd);
        hist_part_finish(even, img, hist);
    }
    hist_part_free(even);
    hist_part_free(odd);
    return ok;
}
