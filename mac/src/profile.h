#pragma once

#include <stddef.h>

#include "describe.h"

// The ICC profile that is stored in a PNG, JPG or TIFF, by content. ImageIO
// makes one up if there is none. free() the result, NULL if there is none or it
// is damaged.
void *profile_read(const struct source *src, size_t *size);
