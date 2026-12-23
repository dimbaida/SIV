#define COBJMACROS
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include "exr.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_TGA
#define STBI_ONLY_HDR
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "stb_image.h"
#pragma clang diagnostic pop

#include "image.h"

#define SAFE_RELEASE(type, p) do { if (p) type##_Release(p); } while (0)

static const wchar_t *const exts[] = {
    L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tif", L".tiff",
    L".tga", L".hdr", L".exr",
};

static const size_t pixel_sizes[] = {
    [DEPTH_U8] = 4, [DEPTH_U16] = 8, [DEPTH_F16] = 8, [DEPTH_F32] = 16,
};

static struct image *image_alloc(int w, int h, enum image_depth depth)
{
    struct image *img = malloc(sizeof(*img));
    if (!img)
        return NULL;
    *img = (struct image){.w = w, .h = h, .depth = depth};
    img->pixels = malloc((size_t)w * h * pixel_sizes[depth]);
    if (!img->pixels) {
        free(img);
        return NULL;
    }
    return img;
}

void image_free(struct image *img)
{
    if (img)
        free(img->pixels);
    free(img);
}

bool image_supported_ext(const wchar_t *path)
{
    const wchar_t *ext = PathFindExtensionW(path);
    for (size_t n = 0; n < ARRAYSIZE(exts); n++) {
        if (!_wcsicmp(ext, exts[n]))
            return true;
    }
    return false;
}

size_t image_pixel_size(const struct image *img)
{
    return pixel_sizes[img->depth];
}

bool image_is_float(const struct image *img)
{
    return img->depth == DEPTH_F16 || img->depth == DEPTH_F32;
}

void image_get_pixel(const struct image *img, int x, int y, int i[4],
                     float f[4])
{
    const char *p = (const char *)img->pixels +
                    ((size_t)y * img->w + x) * image_pixel_size(img);

    if (img->depth == DEPTH_F16) {
        exr_half_to_float((const uint16_t *)p, f, 4);
    } else if (img->depth == DEPTH_F32) {
        memcpy(f, p, 4 * sizeof(float));
    }

    for (int c = 0; c < 4; c++) {
        if (img->depth == DEPTH_U8) {
            i[c] = ((const uint8_t *)p)[c];
            f[c] = i[c] / 255.0f;
        } else if (img->depth == DEPTH_U16) {
            i[c] = ((const uint16_t *)p)[c];
            f[c] = i[c] / 65535.0f;
        } else {
            // fmaxf() also turns NaN into 0.
            i[c] = (int)(fminf(fmaxf(f[c], 0), 1) * 255 + 0.5f);
        }
    }
}

static bool check_size(int64_t w, int64_t h, wchar_t *err, size_t err_len)
{
    if (w < 1 || h < 1) {
        swprintf(err, err_len, L"image is empty");
        return false;
    }
    if (w > IMAGE_MAX_SIZE || h > IMAGE_MAX_SIZE) {
        swprintf(err, err_len, L"%lldx%lld is too large, the limit is %dx%d",
                 w, h, IMAGE_MAX_SIZE, IMAGE_MAX_SIZE);
        return false;
    }
    return true;
}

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

// Apply an EXIF orientation (2-8). Consumes img.
static struct image *apply_orientation(struct image *img, int orientation)
{
    bool swap = orientation >= 5;
    struct image *out = image_alloc(swap ? img->h : img->w,
                                    swap ? img->w : img->h, img->depth);
    if (!out) {
        image_free(img);
        return NULL;
    }

    bool flip_x = orientation == 2 || orientation == 3 ||
                  orientation == 7 || orientation == 8;
    bool flip_y = orientation == 3 || orientation == 4 ||
                  orientation == 6 || orientation == 7;
    size_t size = image_pixel_size(img);
    char *dst = out->pixels;

    for (int y = 0; y < out->h; y++) {
        for (int x = 0; x < out->w; x++) {
            // Position in the source image, before mirroring.
            int sx = swap ? y : x;
            int sy = swap ? x : y;
            if (flip_x)
                sx = img->w - 1 - sx;
            if (flip_y)
                sy = img->h - 1 - sy;
            memcpy(dst, (char *)img->pixels +
                        ((size_t)sy * img->w + sx) * size, size);
            dst += size;
        }
    }

    image_free(img);
    return out;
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

    if (!check_size(w, h, err, err_len))
        goto out;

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
        img = apply_orientation(img, orientation);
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

static struct image *load_stb(const void *data, size_t size, bool hdr,
                              wchar_t *err, size_t err_len)
{
    int w, h, comp;
    if (size > INT_MAX) {
        swprintf(err, err_len, L"file is too large");
        return NULL;
    }
    int len = (int)size;
    if (!stbi_info_from_memory(data, len, &w, &h, &comp))
        goto fail;
    if (!check_size(w, h, err, err_len))
        return NULL;

    void *pixels = hdr ? (void *)stbi_loadf_from_memory(data, len, &w, &h,
                                                        &comp, 4)
                       : stbi_load_from_memory(data, len, &w, &h, &comp, 4);
    if (!pixels)
        goto fail;

    struct image *img = malloc(sizeof(*img));
    if (!img) {
        free(pixels);
        swprintf(err, err_len, L"out of memory");
        return NULL;
    }
    *img = (struct image){w, h, hdr ? DEPTH_F32 : DEPTH_U8, pixels};
    return img;

fail:
    swprintf(err, err_len, L"%hs", stbi_failure_reason());
    return NULL;
}

static int find_channel(const exr_header *hdr, const char *layer,
                        size_t layer_len, const char *name)
{
    for (int n = 0; n < hdr->num_channels; n++) {
        const char *s = hdr->channels[n].name;
        if (!strncmp(s, layer, layer_len) && !strcmp(s + layer_len, name))
            return n;
    }
    return -1;
}

// Find the main color layer: plain RGBA, or else the first "layer.R" etc.
// Unused entries of ch are set to -1. Returns false if there is no color.
static bool find_rgba(const exr_header *hdr, int ch[4])
{
    static const char *const names[4] = {"R", "G", "B", "A"};
    const char *layer = NULL;
    size_t layer_len = 0;

    for (int n = 0; n < hdr->num_channels; n++) {
        const char *s = hdr->channels[n].name;
        const char *dot = strrchr(s, '.');
        size_t len = dot ? dot + 1 - s : 0;
        if (!strcmp(s + len, "R") && (!layer || !len)) {
            layer = s;
            layer_len = len;
        }
    }
    if (!layer)
        return false;
    for (int c = 0; c < 4; c++)
        ch[c] = find_channel(hdr, layer, layer_len, names[c]);
    return true;
}

// Copy one channel of the data window to its place in the display window.
static void copy_exr_channel(struct image *img, int c, const exr_part *part,
                             int src)
{
    const exr_box2i *data = &part->header.data_window;
    const exr_box2i *disp = &part->header.display_window;
    int x0 = max(data->min_x, disp->min_x), x1 = min(data->max_x, disp->max_x);
    int y0 = max(data->min_y, disp->min_y), y1 = min(data->max_y, disp->max_y);
    exr_pixel_type type = part->header.channels[src].pixel_type;

    for (int y = y0; y <= y1; y++) {
        size_t s = (size_t)(y - data->min_y) * part->width + x0 - data->min_x;
        size_t d = ((size_t)(y - disp->min_y) * img->w + x0 - disp->min_x) * 4
                   + c;
        size_t count = (size_t)x1 - x0 + 1;

        if (img->depth == DEPTH_F16) {
            const uint16_t *in = (const uint16_t *)part->images[src] + s;
            uint16_t *out = (uint16_t *)img->pixels + d;
            for (size_t x = 0; x < count; x++)
                out[x * 4] = in[x];
        } else {
            float *out = (float *)img->pixels + d;
            for (size_t x = 0; x < count; x++) {
                if (type == EXR_PIXEL_HALF) {
                    exr_half_to_float((uint16_t *)part->images[src] + s + x,
                                      &out[x * 4], 1);
                } else if (type == EXR_PIXEL_FLOAT) {
                    out[x * 4] = ((float *)part->images[src])[s + x];
                } else {
                    out[x * 4] = (float)((uint32_t *)part->images[src])[s + x];
                }
            }
        }
    }
}

// Alpha is 1 where the file has pixels but no alpha channel.
static void fill_exr_alpha(struct image *img, const exr_header *hdr)
{
    const exr_box2i *data = &hdr->data_window, *disp = &hdr->display_window;
    for (int y = max(data->min_y, disp->min_y);
         y <= min(data->max_y, disp->max_y); y++)
    {
        for (int x = max(data->min_x, disp->min_x);
             x <= min(data->max_x, disp->max_x); x++)
        {
            size_t d = ((size_t)(y - disp->min_y) * img->w + x - disp->min_x)
                       * 4 + 3;
            if (img->depth == DEPTH_F16)
                ((uint16_t *)img->pixels)[d] = 0x3c00;
            else
                ((float *)img->pixels)[d] = 1;
        }
    }
}

static struct image *convert_exr(exr_part *part, wchar_t *err, size_t err_len)
{
    exr_header *hdr = &part->header;
    exr_box2i *data = &hdr->data_window, *disp = &hdr->display_window;
    struct image *img = NULL;
    int ch[4];

    if (exr_part_is_luminance_chroma(part)) {
        float *rgba = NULL;
        int w, h;
        exr_result r = exr_part_yc_to_rgba_float(NULL, part, &rgba, &w, &h);
        if (!EXR_OK(r)) {
            swprintf(err, err_len, L"%hs", exr_result_string(r));
            return NULL;
        }
        img = malloc(sizeof(*img));
        if (!img) {
            free(rgba);
            goto oom;
        }
        *img = (struct image){w, h, DEPTH_F32, rgba};
        return img;
    }

    if (!find_rgba(hdr, ch)) {
        // No color: show luminance, or whatever comes first, as gray.
        int gray = max(find_channel(hdr, "", 0, "Y"), 0);
        int alpha = find_channel(hdr, "", 0, "A");
        ch[0] = ch[1] = ch[2] = gray;
        ch[3] = alpha == gray ? -1 : alpha;
    }

    enum image_depth depth = DEPTH_F16;
    for (int c = 0; c < 4; c++) {
        if (ch[c] < 0)
            continue;
        const exr_channel *info = &hdr->channels[ch[c]];
        if (info->x_sampling != 1 || info->y_sampling != 1) {
            swprintf(err, err_len, L"subsampled channels are not supported");
            return NULL;
        }
        if (info->pixel_type != EXR_PIXEL_HALF)
            depth = DEPTH_F32;
    }

    // Show the display window, unless the pixels are entirely outside of it.
    if (data->min_x > disp->max_x || data->max_x < disp->min_x ||
        data->min_y > disp->max_y || data->max_y < disp->min_y)
        *disp = *data;

    img = image_alloc(disp->max_x - disp->min_x + 1,
                      disp->max_y - disp->min_y + 1, depth);
    if (!img)
        goto oom;
    memset(img->pixels, 0, (size_t)img->w * img->h * image_pixel_size(img));
    for (int c = 0; c < 4; c++) {
        if (ch[c] >= 0)
            copy_exr_channel(img, c, part, ch[c]);
    }
    if (ch[3] < 0)
        fill_exr_alpha(img, hdr);
    return img;

oom:
    swprintf(err, err_len, L"out of memory");
    return NULL;
}

static bool check_box(const exr_box2i *b, wchar_t *err, size_t err_len)
{
    return check_size((int64_t)b->max_x - b->min_x + 1,
                      (int64_t)b->max_y - b->min_y + 1, err, err_len);
}

static struct image *load_exr(const void *data, size_t size, wchar_t *err,
                              size_t err_len)
{
    exr_reader *rd = NULL;
    struct image *img = NULL;
    int index = -1, ch[4];

    exr_set_num_threads(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    exr_result r = exr_reader_open_memory(data, size, NULL, &rd);
    if (EXR_OK(r))
        r = exr_reader_parse_header(rd);
    if (!EXR_OK(r))
        goto fail;

    // Use the first part with color, or else the first one with pixels.
    for (int n = 0; n < exr_reader_num_parts(rd); n++) {
        const exr_header *hdr = exr_reader_part_header(rd, n);
        if (hdr->part_type == EXR_PART_DEEP_SCANLINE ||
            hdr->part_type == EXR_PART_DEEP_TILED || !hdr->num_channels)
            continue;
        bool color = find_rgba(hdr, ch);
        if (index < 0 || color)
            index = n;
        if (color)
            break;
    }
    if (index < 0) {
        swprintf(err, err_len, L"deep EXR images are not supported");
        goto out;
    }

    const exr_header *hdr = exr_reader_part_header(rd, index);
    if (hdr->compression == EXR_COMPRESSION_DWAA ||
        hdr->compression == EXR_COMPRESSION_DWAB) {
        swprintf(err, err_len, L"DWAA/DWAB compression is not supported");
        goto out;
    }
    if (!check_box(&hdr->data_window, err, err_len) ||
        !check_box(&hdr->display_window, err, err_len))
        goto out;

    exr_part part = {0};
    r = exr_reader_read_part(rd, index, &part);
    if (!EXR_OK(r))
        goto fail;
    img = convert_exr(&part, err, err_len);
    exr_part_free(NULL, &part);
    goto out;

fail:
    swprintf(err, err_len, L"%hs", exr_result_string(r));
out:
    exr_reader_close(rd);
    return img;
}

struct image *image_load(const wchar_t *path, wchar_t *err, size_t err_len)
{
    const wchar_t *ext = PathFindExtensionW(path);
    bool exr = !_wcsicmp(ext, L".exr");
    bool hdr = !_wcsicmp(ext, L".hdr");
    bool tga = !_wcsicmp(ext, L".tga");
    if (!exr && !hdr && !tga)
        return load_wic(path, err, err_len);

    size_t size;
    void *data = read_file(path, &size, err, err_len);
    if (!data)
        return NULL;
    struct image *img = exr ? load_exr(data, size, err, err_len)
                            : load_stb(data, size, hdr, err, err_len);
    free(data);
    return img;
}
