// Runs the code of the Windows app.
#include <stdio.h>

#include <windows.h>

#include "histogram_run.h"
#include "image_load.h"
#include "load.h"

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

bool test_histogram(struct histogram *hist, const struct image *img)
{
    return histogram_compute(hist, img);
}
