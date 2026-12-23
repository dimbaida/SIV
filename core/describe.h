#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "icc.h"
#include "image.h"

// A file that the app has opened. read returns false if not all of len bytes
// could be read.
struct source {
    void *user;
    uint64_t size;
    bool (*read)(void *user, uint64_t pos, void *dst, size_t len);
};

struct date {
    int year, month, day, hour, minute, second; // local time, year 0 if unknown
};

// What the decoder of the operating system knows. 0 or empty if unknown.
struct system_info {
    const char *format; // "PNG", "JPEG", "TIFF", "BMP", "GIF" or "other"
    int64_t w, h;       // as stored, before the orientation is applied
    char pixel_format[64];
    bool is_float;
    int frames, orientation;
    double dpi_x, dpi_y;
    bool dpi_unsure;    // could also be the default
    int exif_space;     // 1: sRGB, 2: Adobe RGB
    struct icc icc;
    bool icc_unsure;    // could have a profile that the app can't read. Not
                        // used for a PNG or JPG
    int compression, photometric; // TIFF tags, photometric -1 if unknown
    bool predictor, planar, tiled;
    // More than the 72 characters that are shown.
    char camera[320], software[320];
    double exposure, aperture, iso, focal;
    char taken[32];     // EXIF tag 36867, "2020:01:02 03:04:05"
};

// All write one "name  value" line per property to buf, as UTF-8, and cut off
// what doesn't fit.
// Only for FORMAT_EXR, FORMAT_HDR and FORMAT_TGA.
void describe_image(enum image_format format, const struct source *src,
                    const struct date *modified, char *buf, size_t len);
// Reads the headers of PNG and JPG itself. info is NULL if the system didn't
// recognize the file.
void describe_system(const struct system_info *info, const struct source *src,
                     const struct date *modified, char *buf, size_t len);
void describe_error(const char *err, char *buf, size_t len);

// Copies UTF-8 text, for struct system_info. If it is too long, it is cut off
// after a whole character. len is at least 1, and dst always ends in 0.
void describe_copy(char *dst, size_t len, const char *src);
