#import <Foundation/Foundation.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decode.h"
#include "decode_imageio.h"
#include "image_load.h"

int image_open(const char *path, struct stat *st, char *err, size_t err_len)
{
    // Opening a pipe would wait for somebody to write to it.
    int f = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (f < 0 || fstat(f, st))
        snprintf(err, err_len, "%s", strerror(errno));
    else if (S_ISREG(st->st_mode))
        return f;
    else
        snprintf(err, err_len, "%s", S_ISDIR(st->st_mode) ?
                 strerror(EISDIR) : "not a regular file");
    if (f >= 0)
        close(f);
    return -1;
}

// Not mapped, because the file can change while it is decoded.
static void *read_file(const char *path, size_t *size, char *err,
                       size_t err_len)
{
    struct stat st;
    int f = image_open(path, &st, err, err_len);
    if (f < 0)
        return NULL;

    char *data = malloc((size_t)st.st_size + 1);
    if (!data)
        goto fail;

    *size = 0;
    while (*size < (size_t)st.st_size) {
        // read() fails with more than 2 GB at once.
        ssize_t got = read(f, data + *size,
                           MIN((size_t)st.st_size - *size, 1 << 30));
        if (got < 0)
            goto fail;
        if (!got)
            break;
        *size += got;
    }
    close(f);
    return data;

fail:
    snprintf(err, err_len, "%s", strerror(errno));
    close(f);
    free(data);
    return NULL;
}

struct image *image_load(const char *path, const char **note, char *err,
                         size_t err_len)
{
    *note = NULL;
    size_t size;
    void *data = read_file(path, &size, err, err_len);
    if (!data)
        return NULL;

    struct image *img;
    enum image_format format = image_format(path);
    // The loader thread has no pool of its own.
    @autoreleasepool {
        if (format == FORMAT_EXR || format == FORMAT_HDR ||
            format == FORMAT_TGA) {
            int threads = (int)NSProcessInfo.processInfo.activeProcessorCount;
            img = decode_image(format, data, size, threads, err, err_len);
        } else {
            img = decode_imageio(data, size, note, err, err_len);
        }
    }
    free(data);
    return img;
}
