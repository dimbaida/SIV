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

// Counting isn't in core/ yet.
bool test_histogram(struct histogram *hist, const struct image *img)
{
    (void)hist;
    (void)img;
    return false;
}
