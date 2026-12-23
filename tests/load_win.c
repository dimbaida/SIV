// Runs the code of the Windows app.
#include <stdio.h>
#include <stdlib.h>

#include <windows.h>

#include "histogram_run.h"
#include "image_load.h"
#include "info.h"
#include "load.h"
#include "utf8.h"

struct image *test_load(const char *path, char *err, size_t err_len)
{
    wchar_t wide_path[MAX_PATH], wide_err[512] = L"";
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path, MAX_PATH)) {
        snprintf(err, err_len, "path is too long");
        return NULL;
    }

    // WIC needs COM.
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        snprintf(err, err_len, "CoInitializeEx: 0x%08lx", hr);
        return NULL;
    }
    struct image *img = image_load(wide_path, wide_err, ARRAYSIZE(wide_err));
    CoUninitialize();

    if (!img && !WideCharToMultiByte(CP_UTF8, 0, wide_err, -1, err,
                                     (int)err_len, NULL, NULL))
        snprintf(err, err_len, "error text is too long");
    return img;
}

void test_info(const char *path, char *buf, size_t len)
{
    // As large as the app's buffer.
    wchar_t wide_path[MAX_PATH], text[4096];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path, MAX_PATH)) {
        snprintf(buf, len, "path is too long");
        return;
    }
    info_read(wide_path, text, ARRAYSIZE(text));
    char *utf8 = utf8_from_wide(text);
    snprintf(buf, len, "%s", utf8 ? utf8 : "out of memory");
    free(utf8);
}

bool test_histogram(struct histogram *hist, const struct image *img)
{
    return histogram_compute(hist, img);
}
