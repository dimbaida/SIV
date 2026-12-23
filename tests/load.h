#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "histogram.h"
#include "image.h"

// Each program links the version for the code that it tests. On failure,
// returns NULL and writes the reason to err, as UTF-8.
struct image *test_load(const char *path, char *err, size_t err_len);
bool test_histogram(struct histogram *hist, const struct image *img);
