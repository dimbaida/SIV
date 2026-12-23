#pragma once

#include <stddef.h>
#include <wchar.h>

#include "image.h"

// Can be called from any thread that has COM initialized. On failure, returns
// NULL and writes the reason to err.
struct image *image_load(const wchar_t *path, wchar_t *err, size_t err_len);
