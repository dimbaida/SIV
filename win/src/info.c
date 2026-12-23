#define COBJMACROS
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <wincodec.h>

#include "describe.h"
#include "icc.h"
#include "image.h"

#include "info.h"
#include "utf8.h"

#define SAFE_RELEASE(type, p) do { if (p) type##_Release(p); } while (0)

static bool read_file(void *user, uint64_t pos, void *dst, size_t len)
{
    OVERLAPPED o = {.Offset = (DWORD)pos, .OffsetHigh = (DWORD)(pos >> 32)};
    DWORD got;
    return len <= MAXDWORD && ReadFile(user, dst, (DWORD)len, &got, &o) &&
           got == len;
}

static struct date modified_date(HANDLE f)
{
    FILETIME t;
    SYSTEMTIME utc, st;
    if (!GetFileTime(f, NULL, NULL, &t) || !FileTimeToSystemTime(&t, &utc) ||
        !SystemTimeToTzSpecificLocalTime(NULL, &utc, &st))
        return (struct date){0};
    return (struct date){st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                         st.wSecond};
}

// Text that is too long is cut off after a whole character.
static void copy_text(char *dst, size_t size, const char *src)
{
    size_t len = strlen(src);
    if (len >= size) {
        len = size - 1;
        while (len && (src[len] & 0xc0) == 0x80)
            len--;
    }
    memcpy(dst, src, len);
    dst[len] = 0;
}

static void copy_wide(char *dst, size_t size, const wchar_t *src)
{
    char *str = utf8_from_wide(src);
    if (str)
        copy_text(dst, size, str);
    free(str);
}

static bool get_meta(IWICMetadataQueryReader *meta, const wchar_t *name,
                     PROPVARIANT *v)
{
    PropVariantInit(v);
    return meta && SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(meta,
                                 name, v)) && v->vt != VT_EMPTY;
}

// Returns def if missing or not a number.
static double meta_number(IWICMetadataQueryReader *meta, const wchar_t *name,
                          double def)
{
    PROPVARIANT v;
    if (get_meta(meta, name, &v)) {
        switch (v.vt) {
        case VT_UI1: def = v.bVal; break;
        case VT_UI2: def = v.uiVal; break;
        case VT_UI4: def = v.ulVal; break;
        case VT_R8: def = v.dblVal; break;
        // Some ISO tags contain more than one number.
        case VT_VECTOR | VT_UI2:
            if (v.caui.cElems)
                def = v.caui.pElems[0];
            break;
        }
    }
    PropVariantClear(&v);
    return def;
}

// Also def if it is too large.
static int meta_int(IWICMetadataQueryReader *meta, const wchar_t *name, int def)
{
    double v = meta_number(meta, name, def);
    return v >= INT_MIN && v <= INT_MAX ? (int)v : def;
}

// Doesn't change dst if missing or not text.
static void meta_text(IWICMetadataQueryReader *meta, const wchar_t *name,
                      char *dst, size_t size)
{
    PROPVARIANT v;
    if (get_meta(meta, name, &v)) {
        if (v.vt == VT_LPWSTR && v.pwszVal)
            copy_wide(dst, size, v.pwszVal);
        else if (v.vt == VT_LPSTR && v.pszVal)
            copy_text(dst, size, v.pszVal);
        else if (v.vt == (VT_VECTOR | VT_LPWSTR) && v.calpwstr.cElems)
            copy_wide(dst, size, v.calpwstr.pElems[0]);
    }
    PropVariantClear(&v);
}

static void read_icc(IWICImagingFactory *wic, IWICBitmapFrameDecode *frame,
                     struct icc *icc)
{
    IWICColorContext *ctx[8] = {0};
    UINT count = 0;
    if (FAILED(IWICBitmapFrameDecode_GetColorContexts(frame, 0, NULL, &count)))
        return;
    count = min(count, ARRAYSIZE(ctx));
    for (UINT n = 0; n < count; n++) {
        if (FAILED(IWICImagingFactory_CreateColorContext(wic, &ctx[n])))
            count = n;
    }
    UINT got = 0;
    if (count && SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(frame, count,
                               ctx, &got))) {
        for (UINT n = 0; n < min(count, got); n++) {
            WICColorContextType type;
            UINT size = 0;
            if (FAILED(IWICColorContext_GetType(ctx[n], &type)))
                continue;
            if (type == WICColorContextProfile && !icc->valid) {
                IWICColorContext_GetProfileBytes(ctx[n], 0, NULL, &size);
                uint8_t *p = size ? malloc(size) : NULL;
                if (p && SUCCEEDED(IWICColorContext_GetProfileBytes(ctx[n],
                                       size, p, &size)))
                    icc_parse(icc, p, size);
                free(p);
            }
        }
    }
    for (UINT n = 0; n < ARRAYSIZE(ctx); n++)
        SAFE_RELEASE(IWICColorContext, ctx[n]);
}

// What the decoder outputs, for example "48bpp RGB".
static void read_pixel_format(IWICImagingFactory *wic,
                              IWICBitmapFrameDecode *frame,
                              struct system_info *info)
{
    GUID fmt;
    IWICComponentInfo *comp = NULL;
    IWICPixelFormatInfo2 *fi = NULL;
    WICPixelFormatNumericRepresentation rep = 0;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetPixelFormat(frame, &fmt)) &&
        SUCCEEDED(IWICImagingFactory_CreateComponentInfo(wic, &fmt, &comp)))
    {
        wchar_t str[64];
        UINT len;
        if (SUCCEEDED(IWICComponentInfo_GetFriendlyName(comp, ARRAYSIZE(str),
                                                        str, &len)))
            copy_wide(info->pixel_format, sizeof(info->pixel_format), str);
        if (SUCCEEDED(IWICComponentInfo_QueryInterface(comp,
                          &IID_IWICPixelFormatInfo2, (void **)&fi)))
            IWICPixelFormatInfo2_GetNumericRepresentation(fi, &rep);
    }
    info->is_float = rep == WICPixelFormatNumericRepresentationFloat;
    SAFE_RELEASE(IWICPixelFormatInfo2, fi);
    SAFE_RELEASE(IWICComponentInfo, comp);
}

static void read_metadata(IWICMetadataQueryReader *meta, bool is_tiff,
                          struct system_info *info)
{
    if (is_tiff) {
        // The values without a tag are those of the TIFF specification.
        info->compression = meta_int(meta, L"/ifd/{ushort=259}", 1);
        info->photometric = meta_int(meta, L"/ifd/{ushort=262}", -1);
        info->predictor = meta_int(meta, L"/ifd/{ushort=317}", 1) > 1;
        info->planar = meta_int(meta, L"/ifd/{ushort=284}", 1) == 2;
        info->tiled = meta_int(meta, L"/ifd/{ushort=322}", 0) > 0;
    }
    info->exif_space = meta_int(meta, is_tiff ?
                                L"/ifd/exif/{ushort=40961}" :
                                L"/app1/ifd/exif/{ushort=40961}", 0);
    info->orientation = meta_int(meta, L"System.Photo.Orientation", 1);

    meta_text(meta, L"System.Photo.CameraModel", info->camera,
              sizeof(info->camera));
    info->exposure = meta_number(meta, L"System.Photo.ExposureTime", 0);
    info->aperture = meta_number(meta, L"System.Photo.FNumber", 0);
    info->iso = meta_number(meta, L"System.Photo.ISOSpeed", 0);
    info->focal = meta_number(meta, L"System.Photo.FocalLength", 0);
    // System.Photo.DateTaken would depend on the time zone.
    meta_text(meta, is_tiff ? L"/ifd/exif/{ushort=36867}" :
                              L"/app1/ifd/exif/{ushort=36867}",
              info->taken, sizeof(info->taken));
    meta_text(meta, L"System.ApplicationName", info->software,
              sizeof(info->software));
}

// Returns false if WIC doesn't recognize the file.
static bool read_wic(const wchar_t *path, struct system_info *info)
{
    IWICImagingFactory *wic = NULL;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICMetadataQueryReader *meta = NULL;
    GUID container = {0};
    UINT frames = 0, w = 0, h = 0;

    // Does nothing if already done on this thread.
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
                                  CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void **)&wic);
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateDecoderFromFilename(wic, path, NULL,
                GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    }
    if (SUCCEEDED(hr))
        hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
    if (FAILED(hr))
        goto out;

    IWICBitmapDecoder_GetContainerFormat(dec, &container);
    IWICBitmapDecoder_GetFrameCount(dec, &frames);
    IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &meta);

    bool is_tiff = IsEqualGUID(&container, &GUID_ContainerFormatTiff);
    info->format =
        IsEqualGUID(&container, &GUID_ContainerFormatPng) ? "PNG" :
        IsEqualGUID(&container, &GUID_ContainerFormatJpeg) ? "JPEG" :
        is_tiff ? "TIFF" :
        IsEqualGUID(&container, &GUID_ContainerFormatBmp) ? "BMP" :
        IsEqualGUID(&container, &GUID_ContainerFormatGif) ? "GIF" : "other";
    info->frames = (int)frames;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h))) {
        info->w = w;
        info->h = h;
    }
    double x, y;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetResolution(frame, &x, &y))) {
        info->dpi_x = x;
        info->dpi_y = y;
        // 96 is also what WIC returns if there is none.
        info->dpi_unsure = x == 96 && y == 96;
    }
    read_pixel_format(wic, frame, info);
    read_icc(wic, frame, &info->icc);
    read_metadata(meta, is_tiff, info);

out:
    SAFE_RELEASE(IWICMetadataQueryReader, meta);
    SAFE_RELEASE(IWICBitmapFrameDecode, frame);
    SAFE_RELEASE(IWICBitmapDecoder, dec);
    SAFE_RELEASE(IWICImagingFactory, wic);
    return SUCCEEDED(hr);
}

void info_read(const wchar_t *path, wchar_t *buf, size_t len)
{
    char text[3 * 4096];
    HANDLE f = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        describe_error("can't open the file", text, sizeof(text));
        utf8_to_wide(text, buf, len);
        return;
    }

    LARGE_INTEGER size = {0};
    GetFileSizeEx(f, &size);
    struct source src = {f, size.QuadPart, read_file};
    struct date modified = modified_date(f);
    char *name = utf8_from_wide(path);
    enum image_format format = name ? image_format(name) : FORMAT_NONE;
    free(name);
    if (format == FORMAT_NONE || format == FORMAT_SYSTEM) {
        struct system_info info = {.photometric = -1};
        bool ok = read_wic(path, &info);
        describe_system(ok ? &info : NULL, &src, &modified, text,
                        sizeof(text));
    } else {
        describe_image(format, &src, &modified, text, sizeof(text));
    }
    CloseHandle(f);
    utf8_to_wide(text, buf, len);
}
