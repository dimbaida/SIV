// Prints what the code returns for image files, sorted by name: one line per
// file, or for info the name and then the lines of the text. The same on every
// system, to compare it with the files in golden/.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "load.h"

static uint64_t fnv1a(const void *data, size_t size)
{
    const uint8_t *p = data;
    uint64_t hash = 0xcbf29ce484222325;
    for (size_t n = 0; n < size; n++)
        hash = (hash ^ p[n]) * 0x100000001b3;
    return hash;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            name = p + 1;
    }
    return name;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(base_name(*(char *const *)a), base_name(*(char *const *)b));
}

// printf() writes NaN and infinity differently on each system.
static void print_float(float v)
{
    if (isnan(v))
        printf(" nan");
    else if (isinf(v))
        printf(v < 0 ? " -inf" : " inf");
    else
        printf(" %.9g", v);
}

static void print_image(const struct image *img)
{
    static const char *const depths[] = {
        [DEPTH_U8] = "u8", [DEPTH_U16] = "u16",
        [DEPTH_F16] = "f16", [DEPTH_F32] = "f32",
    };
    size_t size = (size_t)img->w * img->h * image_pixel_size(img);
    printf(" %dx%d %s %016llx\n", img->w, img->h, depths[img->depth],
           (unsigned long long)fnv1a(img->pixels, size));
}

static void print_histogram(const struct image *img)
{
    static struct histogram hist;
    if (!test_histogram(&hist, img)) {
        printf(" error: histogram failed\n");
        return;
    }
    for (int c = 0; c < 4; c++) {
        print_float(hist.min[c]);
        print_float(hist.max[c]);
        printf(" %u %u", hist.below[c], hist.above[c]);
    }
    printf(" %016llx\n",
           (unsigned long long)fnv1a(hist.bins, sizeof(hist.bins)));
}

static void print_info(const char *path)
{
    // Enough for 4096 characters in UTF-8.
    static char text[3 * 4096];
    test_info(path, text, sizeof(text));
    printf("\n");
    for (char *line = text, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        // The date of the file is different in every copy of the samples.
        if (strncmp(line, "Modified", 8))
            printf("  %s\n", line);
    }
}

int main(int argc, char **argv)
{
    bool histogram = argc > 1 && !strcmp(argv[1], "histogram");
    bool info = argc > 1 && !strcmp(argv[1], "info");
    if (argc < 3 || (!histogram && !info && strcmp(argv[1], "images"))) {
        fprintf(stderr, "usage: dump images|histogram|info FILE...\n");
        return 1;
    }
#ifdef _WIN32
    // Lines end with LF everywhere.
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    qsort(argv + 2, argc - 2, sizeof(*argv), compare_names);
    for (int n = 2; n < argc; n++) {
        if (info) {
            printf("%s", base_name(argv[n]));
            print_info(argv[n]);
            fflush(stdout);
            continue;
        }
        char err[512] = "";
        struct image *img = test_load(argv[n], err, sizeof(err));
        printf("%s", base_name(argv[n]));
        if (!img)
            printf(" error: %s\n", err);
        else if (histogram)
            print_histogram(img);
        else
            print_image(img);
        // Shows which file it was, if the next one crashes.
        fflush(stdout);
        image_free(img);
    }
    return 0;
}
