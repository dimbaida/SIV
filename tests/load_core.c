// Runs the code in core/.
#include <stdio.h>
#include <stdlib.h>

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

// core/ doesn't describe files yet.
void test_info(const char *path, char *buf, size_t len)
{
    (void)path;
    snprintf(buf, len, "not available");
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
