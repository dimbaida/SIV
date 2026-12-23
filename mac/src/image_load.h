#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "image.h"

// Reads a file and chooses the decoder. Can be called from any thread.
// converted is true if the values aren't the stored ones. On failure, returns
// NULL and writes the reason to err, as UTF-8.
struct image *image_load(const char *path, bool *converted, char *err,
                         size_t err_len);
