#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>

#include "image.h"

// Reads a file and chooses the decoder. Can be called from any thread.
// note is what the user has to know about the values, or NULL if they are
// exactly the stored ones. On failure, returns NULL and writes the reason to
// err, as UTF-8.
struct image *image_load(const char *path, const char **note, char *err,
                         size_t err_len);

// Opens a regular file for reading, without waiting if it is a pipe. On
// failure, returns -1 and writes the reason to err.
int image_open(const char *path, struct stat *st, char *err, size_t err_len);
