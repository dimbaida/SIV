#define COBJMACROS
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <wincodec.h>

#include "decode.h"
#include "image_load.h"
#include "utf8.h"

#define SAFE_RELEASE(type, p) do { if (p) type##_Release(p); } while (0)

static void set_win_error(DWORD code, wchar_t *err, size_t err_len)
{
    DWORD len = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
                               FORMAT_MESSAGE_IGNORE_INSERTS |
                               FORMAT_MESSAGE_MAX_WIDTH_MASK,
                               NULL, code, 0, err, (DWORD)err_len, NULL);
    if (!len)
        swprintf(err, err_len, L"error 0x%08lx", code);
}

static void *read_file(const wchar_t *path, size_t *size, wchar_t *err,
                       size_t err_len)
{
    char *data = NULL;
    LARGE_INTEGER len;
    HANDLE f = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                           NULL);
    if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &len))
        goto fail;

    data = malloc(len.QuadPart + 1);
    if (!data) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto fail;
    }

    *size = 0;
    while (*size < (size_t)len.QuadPart) {
        DWORD chunk = (DWORD)min(len.QuadPart - *size, 1 << 30);
        DWORD got;
        if (!ReadFile(f, data + *size, chunk, &got, NULL))
            goto fail;
        if (!got)
            break;
        *size += got;
    }
    CloseHandle(f);
    return data;

fail:
    set_win_error(GetLastError(), err, err_len);
    if (f != INVALID_HANDLE_VALUE)
        CloseHandle(f);
    free(data);
    return NULL;
}

static int wic_orientation(IWICBitmapFrameDecode *frame)
{
    IWICMetadataQueryReader *meta = NULL;
    int res = 1;
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &meta)))
        return res;

    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(meta,
                      L"System.Photo.Orientation", &v)) &&
        v.vt == VT_UI2 && v.uiVal >= 1 && v.uiVal <= 8)
        res = v.uiVal;
    PropVariantClear(&v);
    IWICMetadataQueryReader_Release(meta);
    return res;
}

// Choose the smallest depth that holds the source without loss.
static HRESULT wic_depth(IWICImagingFactory *wic, IWICBitmapFrameDecode *frame,
                         GUID *fmt, enum image_depth *depth)
{
    IWICComponentInfo *comp = NULL;
    IWICPixelFormatInfo2 *info = NULL;
    WICPixelFormatNumericRepresentation rep;
    UINT channels, bits = 0;

    HRESULT hr = IWICBitmapFrameDecode_GetPixelFormat(frame, fmt);
    if (SUCCEEDED(hr))
        hr = IWICImagingFactory_CreateComponentInfo(wic, fmt, &comp);
    if (SUCCEEDED(hr)) {
        hr = IWICComponentInfo_QueryInterface(comp, &IID_IWICPixelFormatInfo2,
                                              (void **)&info);
    }
    if (SUCCEEDED(hr))
        hr = IWICPixelFormatInfo2_GetNumericRepresentation(info, &rep);
    if (SUCCEEDED(hr))
        hr = IWICPixelFormatInfo2_GetChannelCount(info, &channels);
    // Not all bits of a pixel have to be used, so look at the channel masks.
    for (UINT c = 0; SUCCEEDED(hr) && c < channels; c++) {
        BYTE mask[16];
        UINT len, count = 0;
        hr = IWICPixelFormatInfo2_GetChannelMask(info, c, sizeof(mask), mask,
                                                 &len);
        for (UINT n = 0; SUCCEEDED(hr) && n < len; n++)
            count += __popcnt(mask[n]);
        bits = max(bits, count);
    }
    if (SUCCEEDED(hr)) {
        if (rep == WICPixelFormatNumericRepresentationFloat ||
            rep == WICPixelFormatNumericRepresentationFixed)
            *depth = DEPTH_F32;
        else if (rep != WICPixelFormatNumericRepresentationIndexed && bits > 8)
            *depth = DEPTH_U16;
        else
            *depth = DEPTH_U8;
    }

    SAFE_RELEASE(IWICPixelFormatInfo2, info);
    SAFE_RELEASE(IWICComponentInfo, comp);
    return hr;
}

// Convert packed gray at the start of the buffer to RGBA, in place.
static void expand_gray16(struct image *img)
{
    uint16_t *p = img->pixels;
    for (size_t n = (size_t)img->w * img->h; n-- > 0;) {
        uint16_t gray = p[n];
        p[n * 4 + 0] = p[n * 4 + 1] = p[n * 4 + 2] = gray;
        p[n * 4 + 3] = 0xffff;
    }
}

static struct image *load_wic(const wchar_t *path, wchar_t *err,
                              size_t err_len)
{
    IWICImagingFactory *wic = NULL;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *conv = NULL;
    struct image *img = NULL;
    enum image_depth depth;
    GUID native;
    UINT w, h;

    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
                                  CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void **)&wic);
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateDecoderFromFilename(wic, path, NULL,
                GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    }
    if (SUCCEEDED(hr))
        hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
    if (SUCCEEDED(hr))
        hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    if (SUCCEEDED(hr))
        hr = wic_depth(wic, frame, &native, &depth);
    if (SUCCEEDED(hr))
        hr = IWICImagingFactory_CreateFormatConverter(wic, &conv);
    if (FAILED(hr))
        goto done;

    char reason[256];
    if (!image_check_size(w, h, reason, sizeof(reason))) {
        utf8_to_wide(reason, err, err_len);
        goto out;
    }

    // WIC converts 16-bit gray to RGBA with rounding errors, so do it here.
    bool gray16 = IsEqualGUID(&native, &GUID_WICPixelFormat16bppGray);
    const GUID *fmt = gray16 ? &GUID_WICPixelFormat16bppGray :
                      depth == DEPTH_U8 ? &GUID_WICPixelFormat32bppRGBA :
                      depth == DEPTH_U16 ? &GUID_WICPixelFormat64bppRGBA :
                                           &GUID_WICPixelFormat128bppRGBAFloat;
    hr = IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)frame, fmt,
                                        WICBitmapDitherTypeNone, NULL, 0,
                                        WICBitmapPaletteTypeCustom);
    if (FAILED(hr))
        goto done;

    img = image_alloc(w, h, depth);
    if (!img) {
        hr = E_OUTOFMEMORY;
        goto done;
    }

    // The buffer size is only 32 bits, so very large images need two steps.
    UINT stride = w * (gray16 ? 2 : (UINT)image_pixel_size(img));
    int max_rows = INT_MAX / stride;
    for (int y = 0; y < img->h && SUCCEEDED(hr); y += max_rows) {
        WICRect rc = {0, y, img->w, min(max_rows, img->h - y)};
        hr = IWICFormatConverter_CopyPixels(conv, &rc, stride,
                                            stride * rc.Height,
                                            (BYTE *)img->pixels +
                                            (size_t)y * stride);
    }
    if (FAILED(hr))
        goto done;
    if (gray16)
        expand_gray16(img);

    int orientation = wic_orientation(frame);
    if (orientation > 1) {
        img = image_orient(img, orientation);
        if (!img)
            hr = E_OUTOFMEMORY;
    }

done:
    if (FAILED(hr)) {
        if (hr == WINCODEC_ERR_COMPONENTNOTFOUND)
            swprintf(err, err_len, L"not a supported image");
        else
            set_win_error(hr, err, err_len);
        image_free(img);
        img = NULL;
    }
out:
    SAFE_RELEASE(IWICFormatConverter, conv);
    SAFE_RELEASE(IWICBitmapFrameDecode, frame);
    SAFE_RELEASE(IWICBitmapDecoder, dec);
    SAFE_RELEASE(IWICImagingFactory, wic);
    return img;
}

struct image *image_load(const wchar_t *path, wchar_t *err, size_t err_len)
{
    char *name = utf8_from_wide(path);
    if (!name) {
        swprintf(err, err_len, L"out of memory");
        return NULL;
    }
    enum image_format format = image_format(name);
    free(name);
    if (format != FORMAT_EXR && format != FORMAT_HDR && format != FORMAT_TGA)
        return load_wic(path, err, err_len);

    size_t size;
    void *data = read_file(path, &size, err, err_len);
    if (!data)
        return NULL;
    char reason[256] = "";
    struct image *img = decode_image(format, data, size,
                            GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
                            reason, sizeof(reason));
    if (!img)
        utf8_to_wide(reason, err, err_len);
    free(data);
    return img;
}
