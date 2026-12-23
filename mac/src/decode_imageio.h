#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "image.h"

// PNG, JPG, TIFF, GIF and BMP, by content. data is the whole file. converted
// is true if the values aren't the stored ones, because the file isn't RGB or
// gray. On failure, returns NULL and writes the reason to err.
struct image *decode_imageio(const void *data, size_t size, bool *converted,
                             char *err, size_t err_len);
