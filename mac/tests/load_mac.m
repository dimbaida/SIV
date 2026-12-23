// Runs the code of the Mac app. The rest of load.h comes from load_core.c,
// which run.sh compiles with other names for what is here.
#include "histogram_run.h"
#include "image_load.h"
#include "info.h"
#include "load.h"

struct image *test_load(const char *path, char *err, size_t err_len)
{
    const char *note;
    return image_load(path, &note, err, err_len);
}

void test_info(const char *path, char *buf, size_t len)
{
    @autoreleasepool {
        snprintf(buf, len, "%s", info_read(@(path)).UTF8String);
    }
}

bool test_histogram(struct histogram *hist, const struct image *img)
{
    return histogram_compute(hist, img);
}
