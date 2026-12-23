#define COBJMACROS
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include "exr.h"

#include "info.h"

#define SAFE_RELEASE(type, p) do { if (p) type##_Release(p); } while (0)

#define MAX_EXR_ATTRS 16
#define MAX_VALUE 72 // characters

struct info {
    wchar_t *buf;
    size_t len, pos;
};

static void add(struct info *s, const wchar_t *name, const wchar_t *fmt, ...)
{
    wchar_t val[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(val, ARRAYSIZE(val), _TRUNCATE, fmt, ap);
    va_end(ap);

    // Values from files can contain anything, but have to stay on one line.
    size_t n = 0;
    for (; val[n]; n++) {
        if (val[n] < 32)
            val[n] = ' ';
    }
    while (n && val[n - 1] == ' ')
        val[--n] = 0;
    if (!n)
        return;
    if (n > MAX_VALUE)
        wcscpy(val + MAX_VALUE - 3, L"...");

    int res = _snwprintf_s(s->buf + s->pos, s->len - s->pos, _TRUNCATE,
                           L"%s%-13s %s", s->pos ? L"\n" : L"", name, val);
    s->pos = res < 0 ? wcslen(s->buf) : s->pos + res;
}

static bool read_at(HANDLE f, uint64_t pos, void *dst, DWORD len)
{
    OVERLAPPED o = {.Offset = (DWORD)pos, .OffsetHigh = (DWORD)(pos >> 32)};
    DWORD got;
    return ReadFile(f, dst, len, &got, &o) && got == len;
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint32_t be16(const uint8_t *p)
{
    return p[0] << 8 | p[1];
}

static uint32_t le16(const uint8_t *p)
{
    return p[1] << 8 | p[0];
}

static void add_file(struct info *s, HANDLE f)
{
    LARGE_INTEGER size;
    if (GetFileSizeEx(f, &size)) {
        wchar_t str[32];
        StrFormatByteSizeW(size.QuadPart, str, ARRAYSIZE(str));
        if (size.QuadPart < 1024)
            add(s, L"File size", L"%lld bytes", size.QuadPart);
        else
            add(s, L"File size", L"%s (%lld bytes)", str, size.QuadPart);
    }
    FILETIME t;
    SYSTEMTIME utc, st;
    if (GetFileTime(f, NULL, NULL, &t) && FileTimeToSystemTime(&t, &utc) &&
        SystemTimeToTzSpecificLocalTime(NULL, &utc, &st))
    {
        add(s, L"Modified", L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear,
            st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }
}

static void add_size(struct info *s, int64_t w, int64_t h)
{
    int64_t a = w, b = h;
    while (b) {
        int64_t t = a % b;
        a = b;
        b = t;
    }
    if (w < 1 || h < 1)
        return;
    wchar_t mp[32] = L"", ratio[48] = L"";
    if (w * h >= 10000)
        swprintf(mp, ARRAYSIZE(mp), L", %.2f MP", w * h / 1e6);
    if (h / a <= 32)
        swprintf(ratio, ARRAYSIZE(ratio), L"%lld:%lld = ", w / a, h / a);
    add(s, L"Resolution", L"%lldx%lld%s, aspect %s%.4g", w, h, mp, ratio,
        (double)w / h);
}

// --- ICC profiles

struct icc {
    bool valid;
    wchar_t name[128];
    wchar_t gamma[64];
    wchar_t space[5];
    int major, minor;
};

static const uint8_t *icc_tag(const uint8_t *p, size_t size, const char *tag,
                              size_t *tag_size)
{
    uint32_t count = be32(p + 128);
    for (uint32_t n = 0; n < count && 132 + (n + 1) * 12ull <= size; n++) {
        const uint8_t *e = p + 132 + n * 12;
        uint32_t off = be32(e + 4), len = be32(e + 8);
        if (!memcmp(e, tag, 4) && len >= 12 && (uint64_t)off + len <= size) {
            *tag_size = len;
            return p + off;
        }
    }
    return NULL;
}

static void parse_icc(struct icc *icc, const uint8_t *p, size_t size)
{
    if (size < 132 || memcmp(p + 36, "acsp", 4))
        return;
    icc->valid = true;
    icc->major = p[8];
    icc->minor = p[9] >> 4;
    for (int n = 0; n < 4; n++)
        icc->space[n] = p[16 + n];

    size_t len;
    const uint8_t *t = icc_tag(p, size, "desc", &len);
    if (t && !memcmp(t, "desc", 4)) {
        size_t n = min(min(be32(t + 8), len - 12), ARRAYSIZE(icc->name) - 1);
        for (size_t i = 0; i < n; i++)
            icc->name[i] = t[12 + i];
    } else if (t && !memcmp(t, "mluc", 4) && len >= 28) {
        size_t n = be32(t + 20) / 2, off = be32(t + 24);
        n = min(n, ARRAYSIZE(icc->name) - 1);
        for (size_t i = 0; i < n && off + i * 2 + 2 <= len; i++)
            icc->name[i] = (wchar_t)be16(t + off + i * 2);
    }

    t = icc_tag(p, size, "rTRC", &len);
    if (!t)
        t = icc_tag(p, size, "kTRC", &len);
    if (!t)
        return;
    uint32_t count = be32(t + 8);
    if (!memcmp(t, "curv", 4)) {
        if (count == 0) {
            wcscpy(icc->gamma, L"1 (linear)");
        } else if (count == 1 && len >= 14) {
            swprintf(icc->gamma, ARRAYSIZE(icc->gamma), L"%.4g",
                     be16(t + 12) / 256.0);
        } else if (len >= 12 + count * 2ull) {
            // Describe a table by the exponent at its middle.
            double v = be16(t + 12 + count / 2 * 2) / 65535.0;
            double x = (count / 2) / (count - 1.0);
            swprintf(icc->gamma, ARRAYSIZE(icc->gamma),
                     L"about %.2f (table of %u)", log(v) / log(x), count);
        }
    } else if (!memcmp(t, "para", 4) && len >= 16) {
        int type = be16(t + 8);
        double g = (int32_t)be32(t + 12) / 65536.0;
        swprintf(icc->gamma, ARRAYSIZE(icc->gamma), type ?
                 L"%.4g with linear part" : L"%.4g", g);
    }
}

// --- PNG

struct png {
    bool valid, has_icc;
    uint8_t ihdr[13];
    uint32_t gamma;   // times 100000, 0 if missing
    int intent;       // of sRGB, -1 if missing
    uint8_t cicp[4];  // all 0 if missing
};

static void parse_png(struct png *png, HANDLE f)
{
    uint8_t head[8];
    uint64_t pos = 8;
    if (!read_at(f, 0, head, 8) || memcmp(head, "\x89PNG\r\n\x1a\n", 8))
        return;
    while (read_at(f, pos, head, 8) && memcmp(head + 4, "IDAT", 4)) {
        uint32_t len = be32(head);
        uint8_t d[13] = {0};
        read_at(f, pos + 8, d, min(len, sizeof(d)));
        if (!memcmp(head + 4, "IHDR", 4) && len == 13) {
            memcpy(png->ihdr, d, 13);
            png->valid = true;
        } else if (!memcmp(head + 4, "gAMA", 4)) {
            png->gamma = be32(d);
        } else if (!memcmp(head + 4, "sRGB", 4)) {
            png->intent = d[0];
        } else if (!memcmp(head + 4, "iCCP", 4)) {
            png->has_icc = true;
        } else if (!memcmp(head + 4, "cICP", 4)) {
            memcpy(png->cicp, d, 4);
        }
        pos += 12ull + len;
    }
}

static void add_png(struct info *s, const struct png *png)
{
    static const wchar_t *const types[7] = {
        L"gray", NULL, L"RGB", L"palette", L"gray + alpha", NULL, L"RGBA",
    };
    int type = png->ihdr[9];
    const wchar_t *name = type < 7 && types[type] ? types[type] : L"unknown";
    add(s, L"Stored as", L"%s, %d bits per %s%s", name, png->ihdr[8],
        type == 3 ? L"index" : L"channel",
        png->ihdr[12] ? L", interlaced" : L"");
    add(s, L"Compression", L"Deflate");
}

static const wchar_t *cicp_primaries(int n)
{
    switch (n) {
    case 1: return L"Rec.709";
    case 9: return L"Rec.2020";
    case 11: return L"DCI-P3";
    case 12: return L"Display P3";
    default: return L"unknown primaries";
    }
}

static const wchar_t *cicp_transfer(int n)
{
    switch (n) {
    case 1: case 6: case 14: case 15: return L"Rec.709 curve";
    case 4: return L"2.2";
    case 5: return L"2.8";
    case 8: return L"1 (linear)";
    case 13: return L"sRGB curve (about 2.2)";
    case 16: return L"PQ (HDR)";
    case 18: return L"HLG (HDR)";
    default: return L"unknown";
    }
}

// --- Formats decoded by WIC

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

static void add_meta_string(struct info *s, const wchar_t *label,
                            IWICMetadataQueryReader *meta, const wchar_t *name)
{
    PROPVARIANT v;
    if (get_meta(meta, name, &v)) {
        SYSTEMTIME st;
        if (v.vt == VT_LPWSTR) {
            add(s, label, L"%s", v.pwszVal);
        } else if (v.vt == VT_LPSTR) {
            add(s, label, L"%hs", v.pszVal);
        } else if (v.vt == (VT_VECTOR | VT_LPWSTR) && v.calpwstr.cElems) {
            add(s, label, L"%s", v.calpwstr.pElems[0]);
        } else if (v.vt == VT_FILETIME &&
                   FileTimeToSystemTime(&v.filetime, &st)) {
            add(s, label, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear,
                st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        }
    }
    PropVariantClear(&v);
}

static void add_photo(struct info *s, IWICMetadataQueryReader *meta)
{
    add_meta_string(s, L"Camera", meta, L"System.Photo.CameraModel");
    double exposure = meta_number(meta, L"System.Photo.ExposureTime", 0);
    double aperture = meta_number(meta, L"System.Photo.FNumber", 0);
    double iso = meta_number(meta, L"System.Photo.ISOSpeed", 0);
    double focal = meta_number(meta, L"System.Photo.FocalLength", 0);
    if (exposure >= 1)
        add(s, L"Exposure", L"%.4g s", exposure);
    else if (exposure > 0)
        add(s, L"Exposure", L"1/%.0f s", 1 / exposure);
    if (aperture > 0)
        add(s, L"Aperture", L"f/%.3g", aperture);
    if (iso > 0)
        add(s, L"ISO", L"%.0f", iso);
    if (focal > 0)
        add(s, L"Focal length", L"%.4g mm", focal);
    add_meta_string(s, L"Taken", meta, L"System.Photo.DateTaken");
    add_meta_string(s, L"Software", meta, L"System.ApplicationName");
}

static void add_tiff(struct info *s, IWICMetadataQueryReader *meta)
{
    int comp = (int)meta_number(meta, L"/ifd/{ushort=259}", 1);
    const wchar_t *name = comp == 1 ? L"none" :
                          comp == 2 || comp == 3 ? L"CCITT Group 3" :
                          comp == 4 ? L"CCITT Group 4" :
                          comp == 5 ? L"LZW" :
                          comp == 6 || comp == 7 ? L"JPEG" :
                          comp == 8 || comp == 32946 ? L"Deflate" :
                          comp == 32773 ? L"PackBits" :
                          comp == 50000 ? L"ZSTD" : L"unknown";
    bool predictor = meta_number(meta, L"/ifd/{ushort=317}", 1) > 1;
    add(s, L"Compression", L"%s%s", name, predictor ? L" + predictor" : L"");

    int photo = (int)meta_number(meta, L"/ifd/{ushort=262}", -1);
    bool planar = meta_number(meta, L"/ifd/{ushort=284}", 1) == 2;
    double tile = meta_number(meta, L"/ifd/{ushort=322}", 0);
    static const wchar_t *const photos[] = {
        L"gray, white is zero", L"gray", L"RGB", L"palette", L"mask", L"CMYK",
        L"YCbCr", NULL, L"CIELab",
    };
    if (photo >= 0 && photo < (int)ARRAYSIZE(photos) && photos[photo]) {
        add(s, L"Layout", L"%s%s%s", photos[photo],
            planar ? L", planar" : L"", tile > 0 ? L", tiled" : L"");
    }
}

static void add_jpeg(struct info *s, IWICBitmapFrameDecode *frame)
{
    IWICJpegFrameDecode *jpeg = NULL;
    WICJpegFrameHeader h;
    if (FAILED(IWICBitmapFrameDecode_QueryInterface(frame,
                   &IID_IWICJpegFrameDecode, (void **)&jpeg)))
        return;
    if (SUCCEEDED(IWICJpegFrameDecode_GetFrameHeader(jpeg, &h))) {
        // One byte per component, horizontal factor in the high half.
        int hor = (h.SampleFactors >> 4) & 15, ver = h.SampleFactors & 15;
        int chroma_h = (h.SampleFactors >> 12) & 15;
        int chroma_v = (h.SampleFactors >> 8) & 15;
        int x = chroma_h ? hor / chroma_h : 0;
        int y = chroma_v ? ver / chroma_v : 0;
        const wchar_t *sub = h.cComponents == 1 ? L"gray" :
                             h.cComponents == 4 ? L"4 components" :
                             x == 1 && y == 1 ? L"chroma 4:4:4" :
                             x == 2 && y == 1 ? L"chroma 4:2:2" :
                             x == 2 && y == 2 ? L"chroma 4:2:0" :
                             x == 1 && y == 2 ? L"chroma 4:4:0" :
                             x == 4 && y == 1 ? L"chroma 4:1:1" :
                                                L"subsampled chroma";
        add(s, L"Compression", L"JPEG, %s, %s",
            h.ScanType == WICJpegScanTypeProgressive ? L"progressive" :
                                                       L"baseline", sub);
    }
    IWICJpegFrameDecode_Release(jpeg);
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
                    parse_icc(icc, p, size);
                free(p);
            }
        }
    }
    for (UINT n = 0; n < ARRAYSIZE(ctx); n++)
        SAFE_RELEASE(IWICColorContext, ctx[n]);
}

static void add_color(struct info *s, const struct png *png,
                      const struct icc *icc, UINT exif, bool is_float)
{
    // The PNG chunks are in order of precedence.
    if (png->cicp[0]) {
        add(s, L"Color space", L"%s (cICP)", cicp_primaries(png->cicp[0]));
        add(s, L"Gamma", L"%s", cicp_transfer(png->cicp[1]));
    } else if (icc->valid && (!png->valid || png->has_icc)) {
        add(s, L"Color space", L"%s", icc->name[0] ? icc->name :
                                                     L"unnamed profile");
        add(s, L"Gamma", L"%s", icc->gamma[0] ? icc->gamma :
                                                L"defined by the profile");
        add(s, L"ICC profile", L"version %d.%d, %s", icc->major, icc->minor,
            icc->space);
    } else if (png->intent >= 0 || exif == 1) {
        add(s, L"Color space", L"sRGB");
        add(s, L"Gamma", L"sRGB curve (about 2.2)");
    } else if (exif == 2) {
        add(s, L"Color space", L"Adobe RGB (EXIF)");
        add(s, L"Gamma", L"2.2");
    } else {
        add(s, L"Color space", is_float ? L"not specified, shown as linear" :
                                          L"not specified, shown as sRGB");
        if (!png->gamma)
            add(s, L"Gamma", L"not specified");
    }
    if (png->gamma) {
        add(s, png->cicp[0] || png->has_icc || png->intent >= 0 ?
               L"gAMA chunk" : L"Gamma", L"%.4g (stored as %.5g)",
            100000.0 / png->gamma, png->gamma / 100000.0);
    }
}

static void read_wic(struct info *s, const wchar_t *path, HANDLE f)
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
    if (FAILED(hr)) {
        add(s, L"Format", L"not recognized");
        add_file(s, f);
        goto out;
    }

    IWICBitmapDecoder_GetContainerFormat(dec, &container);
    IWICBitmapDecoder_GetFrameCount(dec, &frames);
    IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &meta);

    bool is_png = IsEqualGUID(&container, &GUID_ContainerFormatPng);
    bool is_jpeg = IsEqualGUID(&container, &GUID_ContainerFormatJpeg);
    bool is_tiff = IsEqualGUID(&container, &GUID_ContainerFormatTiff);
    const wchar_t *name =
        is_png ? L"PNG" : is_jpeg ? L"JPEG" : is_tiff ? L"TIFF" :
        IsEqualGUID(&container, &GUID_ContainerFormatBmp) ? L"BMP" :
        IsEqualGUID(&container, &GUID_ContainerFormatGif) ? L"GIF" : L"other";
    add(s, L"Format", L"%s", name);
    add_file(s, f);
    if (SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)))
        add_size(s, w, h);

    struct png png = {.intent = -1};
    if (is_png)
        parse_png(&png, f);
    if (png.valid)
        add_png(s, &png);

    // What the decoder outputs, for example "48bpp RGB".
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
            add(s, L"Pixel format", L"%s", str);
        if (SUCCEEDED(IWICComponentInfo_QueryInterface(comp,
                          &IID_IWICPixelFormatInfo2, (void **)&fi)))
            IWICPixelFormatInfo2_GetNumericRepresentation(fi, &rep);
    }
    SAFE_RELEASE(IWICPixelFormatInfo2, fi);
    SAFE_RELEASE(IWICComponentInfo, comp);

    if (is_jpeg)
        add_jpeg(s, frame);
    if (is_tiff)
        add_tiff(s, meta);

    struct icc icc = {0};
    read_icc(wic, frame, &icc);
    UINT exif = (UINT)meta_number(meta, is_tiff ?
                                  L"/ifd/exif/{ushort=40961}" :
                                  L"/app1/ifd/exif/{ushort=40961}", 0);
    add_color(s, &png, &icc, exif,
              rep == WICPixelFormatNumericRepresentationFloat);

    double dpi_x, dpi_y;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetResolution(frame, &dpi_x, &dpi_y)))
    {
        // 96 is also what WIC returns if there is none.
        add(s, L"Density", L"%.4gx%.4g DPI%s", dpi_x, dpi_y,
            dpi_x == 96 && dpi_y == 96 ? L" (or not specified)" : L"");
    }
    int rot = (int)meta_number(meta, L"System.Photo.Orientation", 1);
    if (rot > 1)
        add(s, L"Orientation", L"EXIF %d (applied)", rot);
    if (frames > 1)
        add(s, L"Frames", L"%u, showing the first", frames);
    add_photo(s, meta);

out:
    SAFE_RELEASE(IWICMetadataQueryReader, meta);
    SAFE_RELEASE(IWICBitmapFrameDecode, frame);
    SAFE_RELEASE(IWICBitmapDecoder, dec);
    SAFE_RELEASE(IWICImagingFactory, wic);
}

// --- TGA

static void read_tga(struct info *s, HANDLE f)
{
    uint8_t h[18], footer[26], gamma[4];
    LARGE_INTEGER size;
    add(s, L"Format", L"TGA");
    add_file(s, f);
    if (!read_at(f, 0, h, sizeof(h)))
        return;

    int type = h[2] & 7, bits = type == 1 ? h[7] : h[16];
    add_size(s, le16(h + 12), le16(h + 14));
    add(s, L"Stored as", L"%s, %d bits per pixel, %d of them alpha",
        type == 1 ? L"palette" : type == 3 ? L"gray" : L"RGB", bits,
        h[17] & 15);
    add(s, L"Compression", h[2] & 8 ? L"RLE" : L"none");
    add(s, L"Row order", h[17] & 32 ? L"top to bottom" : L"bottom to top");
    add(s, L"Color space", L"not specified, shown as sRGB");

    // Version 2 files can have an extension area with a gamma value.
    bool has_gamma = false;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 26 &&
        read_at(f, size.QuadPart - 26, footer, sizeof(footer)) &&
        !memcmp(footer + 8, "TRUEVISION-XFILE", 16))
    {
        uint32_t ext = le16(footer) | le16(footer + 2) << 16;
        has_gamma = ext && read_at(f, ext + 478ull, gamma, sizeof(gamma)) &&
                    le16(gamma + 2);
    }
    if (has_gamma)
        add(s, L"Gamma", L"%.4g", (double)le16(gamma) / le16(gamma + 2));
    else
        add(s, L"Gamma", L"not specified");
}

// --- HDR

static void read_hdr(struct info *s, HANDLE f)
{
    char text[4096];
    DWORD got = 0;
    OVERLAPPED o = {0};
    bool primaries = false, first = true;
    add(s, L"Format", L"Radiance HDR");
    add_file(s, f);
    ReadFile(f, text, sizeof(text) - 1, &got, &o);
    text[got] = 0;

    for (char *line = text; line;) {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        if (!*line) {
            // The size is on the first line after the header.
            int a, b;
            char ya, xa;
            if (next && sscanf(next, "%*c%c %d %*c%c %d", &ya, &a, &xa,
                               &b) == 4)
                add_size(s, ya == 'Y' ? b : a, ya == 'Y' ? a : b);
            break;
        }
        char *value = strchr(line, '=');
        if (value && !first) {
            wchar_t name[32];
            *value++ = 0;
            swprintf(name, ARRAYSIZE(name), L"%.31hs", line);
            add(s, name, L"%hs", value);
            primaries |= !strcmp(line, "PRIMARIES");
        }
        first = false;
        line = next;
    }
    add(s, L"Stored as", L"RGB with a shared exponent, 8 bits each");
    add(s, L"Color space", primaries ? L"linear, see PRIMARIES" :
                                       L"linear, primaries not specified");
    add(s, L"Gamma", L"1 (linear)");
}

// --- EXR

static exr_result exr_read_file(void *user, uint64_t off, uint64_t len,
                                void *dst)
{
    return read_at(user, off, dst, (DWORD)len) ? EXR_SUCCESS : EXR_ERROR_IO;
}

static void add_exr_primaries(struct info *s, const exr_header *hdr)
{
    static const struct {
        const wchar_t *name;
        float xy[8];
    } known[] = {
        {L"Rec.709 / sRGB", {.64f, .33f, .3f, .6f, .15f, .06f, .3127f, .329f}},
        {L"Rec.2020", {.708f, .292f, .17f, .797f, .131f, .046f, .3127f, .329f}},
        {L"P3-D65", {.68f, .32f, .265f, .69f, .15f, .06f, .3127f, .329f}},
        {L"ACEScg (AP1)", {.713f, .293f, .165f, .83f, .128f, .044f, .32168f,
                           .33767f}},
        {L"ACES2065-1 (AP0)", {.7347f, .2653f, 0, 1, .0001f, -.077f, .32168f,
                               .33767f}},
    };
    if (!hdr->has_chromaticities) {
        add(s, L"Color space", L"linear, primaries not specified");
        return;
    }
    const float *c = hdr->chromaticities;
    for (size_t n = 0; n < ARRAYSIZE(known); n++) {
        bool same = true;
        for (int i = 0; i < 8; i++)
            same &= fabsf(c[i] - known[n].xy[i]) < 0.002f;
        if (same) {
            add(s, L"Color space", L"linear, %s", known[n].name);
            return;
        }
    }
    add(s, L"Color space", L"linear, custom primaries");
    add(s, L"Primaries", L"R %.4g,%.4g G %.4g,%.4g B %.4g,%.4g W %.4g,%.4g",
        c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
}

static void add_exr_channels(struct info *s, const exr_header *hdr)
{
    static const wchar_t *const types[] = {L"uint32", L"half", L"float"};
    wchar_t list[256] = L"";
    bool same = true;
    for (int n = 0; n < hdr->num_channels; n++) {
        const exr_channel *c = &hdr->channels[n];
        size_t len = wcslen(list);
        _snwprintf_s(list + len, ARRAYSIZE(list) - len, _TRUNCATE, L"%s%hs",
                     n ? L", " : L"", c->name);
        same &= c->pixel_type == hdr->channels[0].pixel_type;
    }
    if (hdr->num_channels) {
        add(s, L"Depth", L"%s%s", same ? L"" : L"mixed, first is ",
            types[hdr->channels[0].pixel_type % 3]);
    }
    add(s, L"Channels", L"%d: %s", hdr->num_channels, list);
}

static void add_exr_attributes(struct info *s, const exr_header *hdr)
{
    static const char *const skip[] = {
        "channels", "compression", "dataWindow", "displayWindow", "lineOrder",
        "pixelAspectRatio", "screenWindowCenter", "screenWindowWidth", "tiles",
        "type", "name", "chunkCount", "version", "chromaticities", "preview",
    };
    int shown = 0;
    for (int n = 0; n < exr_header_num_attributes(hdr); n++) {
        exr_attribute a;
        if (!EXR_OK(exr_header_get_attribute(hdr, n, &a)))
            continue;
        bool known = false;
        for (size_t i = 0; i < ARRAYSIZE(skip); i++)
            known |= !strcmp(a.name, skip[i]);
        if (known)
            continue;

        wchar_t name[64];
        swprintf(name, ARRAYSIZE(name), L"%.63hs", a.name);
        const float *f = a.data;
        const int32_t *i = a.data;
        float v[3];
        int32_t k[2];
        memcpy(v, f, min(a.size, sizeof(v)));
        memcpy(k, i, min(a.size, sizeof(k)));
        if (!strcmp(a.type_name, "string"))
            add(s, name, L"%.*hs", (int)min(a.size, 256), (const char *)a.data);
        else if (!strcmp(a.type_name, "float") && a.size == 4)
            add(s, name, L"%.6g", v[0]);
        else if (!strcmp(a.type_name, "int") && a.size == 4)
            add(s, name, L"%d", k[0]);
        else if (!strcmp(a.type_name, "v2f") && a.size == 8)
            add(s, name, L"%.6g, %.6g", v[0], v[1]);
        else if (!strcmp(a.type_name, "v3f") && a.size == 12)
            add(s, name, L"%.6g, %.6g, %.6g", v[0], v[1], v[2]);
        else if (!strcmp(a.type_name, "v2i") && a.size == 8)
            add(s, name, L"%d, %d", k[0], k[1]);
        else if (!strcmp(a.type_name, "rational") && a.size == 8)
            add(s, name, L"%d/%u", k[0], (unsigned)k[1]);
        else
            continue;
        if (++shown == MAX_EXR_ATTRS) {
            add(s, L"...", L"more attributes not shown");
            break;
        }
    }
}

static void read_exr(struct info *s, HANDLE f)
{
    static const wchar_t *const comps[] = {
        L"none", L"RLE", L"ZIPS (zip, 1 line)", L"ZIP (zip, 16 lines)", L"PIZ",
        L"PXR24 (lossy)", L"B44 (lossy)", L"B44A (lossy)", L"DWAA (lossy)",
        L"DWAB (lossy)", L"HTJ2K256", L"HTJ2K32", L"ZSTD",
    };
    static const wchar_t *const orders[] = {
        L"increasing Y", L"decreasing Y", L"random",
    };
    LARGE_INTEGER size = {0};
    exr_reader *rd = NULL;

    add(s, L"Format", L"OpenEXR");
    add_file(s, f);
    GetFileSizeEx(f, &size);
    exr_data_source src = {f, exr_read_file, size.QuadPart};
    exr_result r = exr_reader_open_source(&src, NULL, &rd);
    if (EXR_OK(r))
        r = exr_reader_parse_header(rd);
    if (!EXR_OK(r) || exr_reader_num_parts(rd) < 1) {
        add(s, L"Error", L"%hs", exr_result_string(r));
        exr_reader_close(rd);
        return;
    }

    int parts = exr_reader_num_parts(rd);
    const exr_header *hdr = exr_reader_part_header(rd, 0);
    const exr_box2i *d = &hdr->data_window, *v = &hdr->display_window;
    add_size(s, (int64_t)v->max_x - v->min_x + 1,
             (int64_t)v->max_y - v->min_y + 1);
    add_exr_channels(s, hdr);
    add(s, L"Compression", L"%s", (unsigned)hdr->compression <
        ARRAYSIZE(comps) ? comps[hdr->compression] : L"unknown");
    add_exr_primaries(s, hdr);
    add(s, L"Gamma", L"1 (linear)");

    bool deep = hdr->part_type == EXR_PART_DEEP_SCANLINE ||
                hdr->part_type == EXR_PART_DEEP_TILED;
    if (hdr->tiled) {
        add(s, L"Layout", L"%s%ux%u tiles%s", deep ? L"deep, " : L"",
            hdr->tile_x_size, hdr->tile_y_size,
            hdr->level_mode == EXR_TILE_ONE_LEVEL ? L"" : L", mipmapped");
    } else {
        add(s, L"Layout", L"%sscanlines, %s", deep ? L"deep, " : L"",
            orders[hdr->line_order % 3]);
    }
    add(s, L"Data window", L"%d,%d to %d,%d", d->min_x, d->min_y, d->max_x,
        d->max_y);
    add(s, L"Display win.", L"%d,%d to %d,%d", v->min_x, v->min_y, v->max_x,
        v->max_y);
    add(s, L"Pixel aspect", L"%.4g", hdr->pixel_aspect_ratio);

    if (parts > 1) {
        wchar_t list[256] = L"";
        for (int n = 0; n < parts; n++) {
            size_t len = wcslen(list);
            _snwprintf_s(list + len, ARRAYSIZE(list) - len, _TRUNCATE,
                         L"%s%hs", n ? L", " : L"",
                         exr_reader_part_header(rd, n)->name);
        }
        add(s, L"Parts", L"%d: %s", parts, list);
    }
    add_exr_attributes(s, hdr);
    exr_reader_close(rd);
}

void info_read(const wchar_t *path, wchar_t *buf, size_t len)
{
    struct info s = {buf, len, 0};
    buf[0] = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        add(&s, L"Error", L"can't open the file");
        return;
    }

    const wchar_t *ext = PathFindExtensionW(path);
    if (!_wcsicmp(ext, L".exr"))
        read_exr(&s, f);
    else if (!_wcsicmp(ext, L".hdr"))
        read_hdr(&s, f);
    else if (!_wcsicmp(ext, L".tga"))
        read_tga(&s, f);
    else
        read_wic(&s, path, f);
    CloseHandle(f);
}
