#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "image.h"

// PNG, JPG, TIFF, GIF and BMP, by content. data is the whole file. note
// is what the user has to know about the values, or NULL if they are exactly
// the stored ones. On failure, returns NULL and writes the reason to err.
struct image *decode_imageio(const void *data, size_t size, const char **note,
                             char *err, size_t err_len);
