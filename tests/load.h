#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "describe.h"
#include "histogram.h"
#include "image.h"

// Each program links the version for the code that it tests. On failure,
// returns NULL and writes the reason to err, as UTF-8.
struct image *test_load(const char *path, char *err, size_t err_len);
bool test_histogram(struct histogram *hist, const struct image *img);
// The file information, as UTF-8.
void test_info(const char *path, char *buf, size_t len);

// Only in load_core.c. free() the result, NULL if it can't be read.
void *test_read_file(const char *path, size_t *size);

// Only in load_core.c. Reads from memory, which must stay valid, and ends the
// program if something reads much more often than a header needs.
struct test_memory {
    const void *data;
    size_t size;
    int reads;
};
struct source test_source(struct test_memory *memory);
void test_count_read(int *reads);
