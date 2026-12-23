#pragma once

#include <stdbool.h>

#include "histogram.h"

// Looks at every pixel, using all CPU cores. Returns false if out of memory.
bool histogram_compute(struct histogram *hist, const struct image *img);
