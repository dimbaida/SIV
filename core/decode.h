#pragma once

#include <stddef.h>

#include "image.h"

// Only for FORMAT_EXR, FORMAT_HDR and FORMAT_TGA. data is the whole file, and
// threads is how many can be used. tinyexr keeps that number for the whole
// process, so simultaneous calls should pass the same one. On failure, returns
// NULL and writes the reason to err.
struct image *decode_image(enum image_format format, const void *data,
                           size_t size, int threads, char *err, size_t err_len);
