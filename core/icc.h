#pragma once

#include <stdbool.h>
#include <stddef.h>

struct icc {
    bool valid;
    // From the profile. What describe_system() writes is always valid UTF-8,
    // but this can be anything. Empty if the profile doesn't say.
    // The name has room for more than the 72 characters that are shown.
    char name[320], gamma[64], space[5];
    int major, minor;
};

// Reads the header, name and gamma of a color profile. icc->valid is false if
// data isn't one.
void icc_parse(struct icc *icc, const void *data, size_t size);
