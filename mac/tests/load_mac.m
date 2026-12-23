// Runs the code of the Mac app. The rest of load.h comes from load_core.c,
// which run.sh compiles with another name for its test_load().
#include "image_load.h"
#include "load.h"

struct image *test_load(const char *path, char *err, size_t err_len)
{
    const char *note;
    return image_load(path, &note, err, err_len);
}
