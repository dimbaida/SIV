#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_ONLY_PNG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "stb_image.h"
#pragma clang diagnostic pop

#include "bytes.h"
#include "decode_imageio.h"
#include "tiff_info.h"

// How the bytes from ImageIO are laid out.
struct layout {
    int w, h;
    size_t stride;
    int bits;       // of one value: 8, 16 or 32
    int values;     // of one pixel
    bool has_alpha; // the last value
    bool is_float;
    bool inverted;  // 0 is white
};

static struct image *fail(const char *reason, char *err, size_t err_len)
{
    snprintf(err, err_len, "%s", reason);
    return NULL;
}

static bool is_png(const uint8_t *data, size_t size)
{
    return size >= 8 && !memcmp(data, "\x89PNG\r\n\x1a\n", 8);
}

// ImageIO invents missing and damaged pixels without telling. So check that all
// chunks up to the last one are there, and the checksums of those that matter
// for the pixels. Too few pixels with a right checksum aren't noticed. Returns
// NULL if nothing is wrong, or if it isn't a PNG.
static const char *png_problem(const uint8_t *data, size_t size)
{
    static const char cut_off[] = "the file is cut off";
    if (!is_png(data, size))
        return NULL;
    for (size_t pos = 8; size - pos >= 12;) {
        const uint8_t *p = data + pos;
        size_t len = be32(p);
        if (len > size - pos - 12)
            return cut_off;
        // An upper case letter means that the chunk is needed for the pixels.
        // tRNS is the only other one that changes them.
        bool matters = !(p[4] & 0x20) || !memcmp(p + 4, "tRNS", 4);
        if (matters && crc32_z(0, p + 4, len + 4) != be32(p + 8 + len))
            return "the file is damaged";
        if (!memcmp(p + 4, "IEND", 4))
            return NULL;
        pos += len + 12;
    }
    return cut_off;
}

static bool is_byte_mask(uint32_t mask)
{
    return mask && mask / (mask & -mask) == 0xff;
}

// A BMP can have a mask for the bits of each channel. ImageIO reduces more than
// 8 bits to 8, and is wrong by up to 126 for most masks with fewer bits. Only
// these are right. Returns NULL also if there are no masks.
static const char *bmp_problem(const uint8_t *data, size_t size)
{
    static const char unknown[] =
        "macOS can't read BMPs with these color masks correctly";
    // The oldest header has 12 bytes, and nothing about masks.
    uint32_t header = size < 54 ? 0 : le32(data + 14);
    if (header < 40 || le32(data + 30) != 3)
        return NULL;
    // The masks are in the same place for all of these headers, but the older
    // ones have none for alpha.
    uint32_t bits = le16(data + 28);
    if (size < 70 || (header != 40 && header != 52 && header != 56 &&
                      header != 108 && header != 124))
        return unknown;
    uint32_t r = le32(data + 54), g = le32(data + 58);
    uint32_t b = le32(data + 62);
    uint32_t a = header >= 56 ? le32(data + 66) : 0;
    if (bits == 32) {
        return is_byte_mask(r) && is_byte_mask(g) && is_byte_mask(b) &&
               (!a || is_byte_mask(a)) ? NULL : unknown;
    }
    bool right = (r == 0xf800 && g == 0x7e0 && b == 0x1f) ||
                 (r == 0xf00 && g == 0xf0 && b == 0xf);
    return bits == 16 && right && !a ? NULL : unknown;
}

// Returns false for anything that wasn't seen from ImageIO, instead of guessing
// what it means.
static bool get_layout(CGImageRef src, size_t data_size, struct layout *lay)
{
    size_t bits = CGImageGetBitsPerComponent(src);
    size_t pixel_bits = CGImageGetBitsPerPixel(src);
    if ((bits != 8 && bits != 16 && bits != 32) || pixel_bits % bits ||
        pixel_bits / bits > 4)
        return false;
    *lay = (struct layout){
        .w = (int)CGImageGetWidth(src),
        .h = (int)CGImageGetHeight(src),
        .stride = CGImageGetBytesPerRow(src),
        .bits = (int)bits,
        .values = (int)(pixel_bits / bits),
    };
    if (lay->stride < lay->w * pixel_bits / 8 ||
        data_size / lay->stride < (size_t)lay->h)
        return false;

    CGBitmapInfo info = CGImageGetBitmapInfo(src);
    CGBitmapInfo order = info & kCGBitmapByteOrderMask;
    CGBitmapInfo type = info & kCGBitmapFloatInfoMask;
    CGImageAlphaInfo alpha = CGImageGetAlphaInfo(src);
    if (info & ~(kCGBitmapByteOrderMask | kCGBitmapFloatInfoMask |
                 kCGBitmapAlphaInfoMask))
        return false;

    if (type != 0 && type != kCGBitmapFloatComponents)
        return false;
    lay->is_float = type != 0;
    if ((bits == 8 && lay->is_float) || (bits == 32 && !lay->is_float))
        return false;

    // Single bytes in 32-bit big-endian order are in the order of their values.
    bool known = bits == 8 ? order == kCGBitmapByteOrderDefault ||
                             (order == kCGBitmapByteOrder32Big &&
                              lay->values == 4) :
                 bits == 16 ? order == kCGBitmapByteOrder16Little :
                              order == kCGBitmapByteOrder32Little;
    if (!known)
        return false;

    int colors = (int)CGColorSpaceGetNumberOfComponents(
        CGImageGetColorSpace(src));
    lay->has_alpha = alpha == kCGImageAlphaLast ||
                     alpha == kCGImageAlphaPremultipliedLast;
    if (!lay->has_alpha && alpha != kCGImageAlphaNone &&
        alpha != kCGImageAlphaNoneSkipLast)
        return false;
    if (lay->values != colors + (alpha != kCGImageAlphaNone))
        return false;

    // The value that means black and the one that means white, for each color.
    // Wrong for some TIFFs, see decode().
    const CGFloat *range = CGImageGetDecode(src);
    if (range && colors == 1 && !lay->is_float && range[0] == 1 &&
        range[1] == 0) {
        lay->inverted = true;
    } else if (range) {
        for (int c = 0; c < colors; c++) {
            if (range[c * 2] != 0 || range[c * 2 + 1] != 1)
                return false;
        }
    }
    return true;
}

// size is that of one value. Always inlined, so that it is a constant.
static inline __attribute__((always_inline)) void copy_rgba(
    struct image *img, const struct layout *lay, const char *src, size_t size,
    const void *opaque)
{
    int gray = lay->values < 3;
    int g = gray ? 0 : 1, b = gray ? 0 : 2, a = gray ? 1 : 3;
    char *dst = img->pixels;
    for (int y = 0; y < lay->h; y++) {
        const char *p = src + y * lay->stride;
        for (int x = 0; x < lay->w; x++) {
            memcpy(dst, p, size);
            memcpy(dst + size, p + g * size, size);
            memcpy(dst + size * 2, p + b * size, size);
            memcpy(dst + size * 3, lay->has_alpha ? p + a * size : opaque,
                   size);
            p += lay->values * size;
            dst += size * 4;
        }
    }
}

// Rearranges the values without changing them.
static struct image *copy_pixels(const struct layout *lay, const void *src)
{
    enum image_depth depth = lay->bits == 8 ? DEPTH_U8 :
                             lay->bits == 32 ? DEPTH_F32 :
                             lay->is_float ? DEPTH_F16 : DEPTH_U16;
    struct image *img = image_alloc(lay->w, lay->h, depth);
    if (!img)
        return NULL;

    if (depth == DEPTH_U8) {
        copy_rgba(img, lay, src, 1, &(uint8_t){0xff});
    } else if (depth == DEPTH_U16) {
        copy_rgba(img, lay, src, 2, &(uint16_t){0xffff});
    } else if (depth == DEPTH_F16) {
        copy_rgba(img, lay, src, 2, &(uint16_t){0x3c00});
    } else {
        copy_rgba(img, lay, src, 4, &(float){1});
    }

    if (lay->inverted) {
        size_t size = lay->bits / 8;
        uint8_t *p = img->pixels;
        for (size_t n = (size_t)lay->w * lay->h; n-- > 0; p += size * 4) {
            for (size_t c = 0; c < size * 3; c++)
                p[c] = ~p[c];
        }
    }
    return img;
}

// src has numbers of colors. colors are their RGB values.
static struct image *copy_palette(const struct layout *lay, const uint8_t *src,
                                  const uint8_t *colors, size_t count,
                                  char *err, size_t err_len)
{
    struct image *img = image_alloc(lay->w, lay->h, DEPTH_U8);
    if (!img)
        return fail("out of memory", err, err_len);
    uint8_t *dst = img->pixels;
    for (int y = 0; y < lay->h; y++) {
        for (int x = 0; x < lay->w; x++, dst += 4) {
            uint8_t n = src[y * lay->stride + x];
            if (n >= count) {
                image_free(img);
                return fail("a color is missing in the palette", err, err_len);
            }
            memcpy(dst, colors + n * 3, 3);
            dst[3] = 255;
        }
    }
    return img;
}

// tiff is NULL for other formats.
static struct image *load_palette(CGImageRef src, NSData *data,
                                  const struct tiff_info *tiff, char *err,
                                  size_t err_len)
{
    static const char unknown[] = "not a supported pixel layout";
    struct layout lay;
    if (!get_layout(src, data.length, &lay) || lay.bits != 8 ||
        lay.values != 1 || CGImageGetDecode(src))
        return fail(unknown, err, err_len);

    uint8_t colors[256 * 3];
    CGColorSpaceRef space = CGImageGetColorSpace(src);
    size_t count = CGColorSpaceGetColorTableCount(space);
    if (tiff) {
        // It has 16 bits, and ImageIO rounds 0xaeae to 0xaf. Programs write 8
        // bits as v * 257 or v * 256, so the upper half is right for both. Some
        // old ones wrote v itself. Like the tools of libtiff, assume that if no
        // value is 256 or more.
        count = (size_t)tiff->colors;
        if (tiff->bits < 1 || tiff->bits > 8 || count != 1u << tiff->bits)
            return fail(unknown, err, err_len);
        int shift = 0;
        for (size_t n = 0; n < count * 3; n++) {
            if (tiff->palette[n % 3][n / 3] >= 256)
                shift = 8;
        }
        for (size_t n = 0; n < count * 3; n++)
            colors[n] = (uint8_t)(tiff->palette[n % 3][n / 3] >> shift);
    } else {
        if (count > 256 || CGColorSpaceGetModel(CGColorSpaceGetBaseColorSpace(
                space)) != kCGColorSpaceModelRGB)
            return fail(unknown, err, err_len);
        CGColorSpaceGetColorTable(space, colors);
    }
    return copy_palette(&lay, data.bytes, colors, count, err, err_len);
}

// Why the values of a TIFF would be wrong, or NULL if they are right. ImageIO
// reports none of this. info is NULL if it can't be read.
static const char *tiff_problem(const struct tiff_info *info, CGImageRef src)
{
    static const char unknown[] = "not a supported pixel layout";
    CGImageAlphaInfo alpha = CGImageGetAlphaInfo(src);
    bool has_alpha = alpha != kCGImageAlphaNone &&
                     alpha != kCGImageAlphaNoneSkipLast;
    bool is_float = CGImageGetBitmapInfo(src) & kCGBitmapFloatComponents;
    CGColorSpaceModel model = CGColorSpaceGetModel(CGImageGetColorSpace(src));
    bool gray = model == kCGColorSpaceModelMonochrome;
    bool rgb = model == kCGColorSpaceModelRGB;
    if (!info)
        return "the directory of the TIFF is damaged or unusual";

    if (info->sample_format == 2)
        return "signed values aren't supported";
    // 4 is "undefined", which programs use for unsigned.
    if (info->sample_format != (is_float ? 3 : 1) &&
        (is_float || info->sample_format != 4))
        return unknown;
    if (!info->bits)
        return unknown;

    // What the values mean has to be what ImageIO made of it. 6 is YCbCr, which
    // it converts to RGB, like in a JPG.
    int kind = info->photometric;
    // It swaps red and blue.
    if (kind == 6 && info->compression != 7)
        return "YCbCr is only supported in JPG compression";
    if (gray != (kind == 0 || kind == 1) || rgb != (kind == 2 || kind == 6) ||
        (model == kCGColorSpaceModelIndexed) != (kind == 3))
        return unknown;

    int extra = info->samples - (int)CGColorSpaceGetNumberOfComponents(
        CGImageGetColorSpace(src));
    // It returns 255 or NaN instead of alpha.
    if (info->separate && (extra > 0 || has_alpha))
        return "alpha stored separately from the colors isn't supported";
    // With several extra values, it returns black or mixes up the pixels. Only
    // this is right, except that it leaves out all but the first one. A single
    // one is always right. It becomes alpha, even if it isn't marked as that.
    if (extra > 1 && !(kind == 2 && info->bits == 8 && info->alpha_first &&
                       has_alpha))
        return "the TIFF has extra channels that macOS can't read correctly";
    if (extra < 0 || (info->has_alpha && !has_alpha))
        return unknown;
    // It mixes up signed and unsigned values of a and b.
    if (info->separate && model == kCGColorSpaceModelLab)
        return unknown;
    return NULL;
}

static bool all_zero(const struct image *img)
{
    const uint8_t *p = img->pixels;
    size_t size = (size_t)img->w * img->h * image_pixel_size(img);
    for (size_t n = 0; n < size; n++) {
        if (p[n])
            return false;
    }
    return true;
}

// Replaces the pixels of img with those that stb_image reads.
static bool reload_png(struct image *img, NSData *file)
{
    int w, h, channels;
    if (file.length > INT_MAX)
        return false;
    stbi_uc *pixels = stbi_load_from_memory(file.bytes, (int)file.length, &w,
                                            &h, &channels, 4);
    bool ok = pixels && w == img->w && h == img->h;
    if (ok)
        memcpy(img->pixels, pixels, (size_t)w * h * 4);
    stbi_image_free(pixels);
    return ok;
}

// Converts CMYK, Lab and others to sRGB. data are the bytes of src.
static struct image *convert(CGImageRef src, NSData *data, char *err,
                             size_t err_len)
{
    // Drawing would multiply by it.
    CGImageAlphaInfo alpha = CGImageGetAlphaInfo(src);
    if (alpha != kCGImageAlphaNone && alpha != kCGImageAlphaNoneSkipLast)
        return fail("not a supported pixel layout", err, err_len);
    // Rows that are missing would become black.
    size_t row = CGImageGetBytesPerRow(src);
    if (row < (CGImageGetWidth(src) * CGImageGetBitsPerPixel(src) + 7) / 8 ||
        data.length / row < CGImageGetHeight(src))
        return fail("not a supported pixel layout", err, err_len);

    // ARC would release these objects before the last use of the pointers in
    // them, here and in decode().
    // Drawing src itself would decode it again, and not report errors.
    NS_VALID_UNTIL_END_OF_SCOPE
    id provider = CFBridgingRelease(CGDataProviderCreateWithCFData(
        (__bridge CFDataRef)data));
    NS_VALID_UNTIL_END_OF_SCOPE
    id copy = CFBridgingRelease(CGImageCreate(
        CGImageGetWidth(src), CGImageGetHeight(src),
        CGImageGetBitsPerComponent(src), CGImageGetBitsPerPixel(src),
        CGImageGetBytesPerRow(src), CGImageGetColorSpace(src),
        CGImageGetBitmapInfo(src), (__bridge CGDataProviderRef)provider,
        CGImageGetDecode(src), false, CGImageGetRenderingIntent(src)));
    if (!copy)
        return fail("not a supported pixel layout", err, err_len);

    bool deep = CGImageGetBitsPerComponent(src) > 8;
    int w = (int)CGImageGetWidth(src), h = (int)CGImageGetHeight(src);
    struct image *img = image_alloc(w, h, deep ? DEPTH_U16 : DEPTH_U8);
    if (!img)
        return fail("out of memory", err, err_len);
    size_t stride = w * image_pixel_size(img);
    memset(img->pixels, 0, stride * h);

    CGBitmapInfo info = (CGBitmapInfo)kCGImageAlphaNoneSkipLast |
                        (deep ? kCGBitmapByteOrder16Little :
                                kCGBitmapByteOrderDefault);
    NS_VALID_UNTIL_END_OF_SCOPE
    id space = CFBridgingRelease(CGColorSpaceCreateWithName(
        kCGColorSpaceSRGB));
    NS_VALID_UNTIL_END_OF_SCOPE
    id context = CFBridgingRelease(CGBitmapContextCreate(
        img->pixels, w, h, deep ? 16 : 8, stride,
        (__bridge CGColorSpaceRef)space, info));
    if (!context) {
        image_free(img);
        return fail("can't convert the image to RGB", err, err_len);
    }
    CGContextRef target = (__bridge CGContextRef)context;
    CGContextSetInterpolationQuality(target, kCGInterpolationNone);
    CGContextDrawImage(target, CGRectMake(0, 0, w, h),
                       (__bridge CGImageRef)copy);
    CGContextFlush(target);

    for (size_t n = 0; n < (size_t)w * h; n++) {
        if (deep)
            ((uint16_t *)img->pixels)[n * 4 + 3] = 0xffff;
        else
            ((uint8_t *)img->pixels)[n * 4 + 3] = 255;
    }
    return img;
}

// ImageIO knows more formats, but wasn't tested with them. For some it is known
// to change the values, such as PSD, or EXR with another extension.
const char *imageio_format(CGImageSourceRef source)
{
    NSDictionary<NSString *, NSString *> *formats = @{
        @"public.png": @"PNG",
        @"public.jpeg": @"JPEG",
        @"public.tiff": @"TIFF",
        @"com.compuserve.gif": @"GIF",
        @"com.microsoft.bmp": @"BMP",
    };
    NSString *type = (__bridge NSString *)CGImageSourceGetType(source);
    return type ? formats[type].UTF8String : NULL;
}

static bool read_data(void *user, uint64_t pos, void *dst, size_t len)
{
    NSData *file = (__bridge NSData *)user;
    if (pos > file.length || len > file.length - pos)
        return false;
    memcpy(dst, (const char *)file.bytes + pos, len);
    return true;
}

static struct image *decode(NSData *file, const char **note, char *err,
                            size_t err_len)
{
    NS_VALID_UNTIL_END_OF_SCOPE
    NSDictionary *options = @{
        (id)kCGImageSourceShouldAllowFloat: @YES,
        (id)kCGImageSourceShouldCache: @NO,
    };
    CFDictionaryRef cf_options = (__bridge CFDictionaryRef)options;
    NS_VALID_UNTIL_END_OF_SCOPE
    id holder = CFBridgingRelease(CGImageSourceCreateWithData(
        (__bridge CFDataRef)file, cf_options));
    CGImageSourceRef source = (__bridge CGImageSourceRef)holder;
    const char *format = source ? imageio_format(source) : NULL;
    if (!format)
        return fail("not a supported image", err, err_len);

    static const char damaged[] = "damaged, or not a supported kind of image";
    NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(
        source, 0, cf_options));
    NSNumber *width = props[(id)kCGImagePropertyPixelWidth];
    NSNumber *height = props[(id)kCGImagePropertyPixelHeight];
    if (!width || !height)
        return fail(damaged, err, err_len);
    if (!image_check_size(width.longLongValue, height.longLongValue, err,
                          err_len))
        return NULL;
    // It returns the packed bits of a TIFF as if each 16 were a value. 9, 11
    // and more bits are right.
    if ([props[(id)kCGImagePropertyDepth] intValue] == 10) {
        return fail("macOS can't read 10 bits per channel correctly", err,
                    err_len);
    }

    NS_VALID_UNTIL_END_OF_SCOPE
    id image = CFBridgingRelease(CGImageSourceCreateImageAtIndex(
        source, 0, cf_options));
    CGImageRef src = (__bridge CGImageRef)image;
    if (!src)
        return fail(damaged, err, err_len);
    if (!image_check_size(CGImageGetWidth(src), CGImageGetHeight(src), err,
                          err_len))
        return NULL;
    // Not drawn, because that applies color profiles and multiplies by alpha.
    // Known to be wrong already in these bytes, on macOS 26: if a TIFF with 8
    // bits has straight alpha that is 0 everywhere, it becomes 255. Nothing
    // tells it from a TIFF where it is 255, except its pixels. The white of a
    // BMP with 5 bits per channel is 248. Transparent pixels of a GIF are 0,
    // whatever their color in the palette is.
    NSData *data = CFBridgingRelease(CGDataProviderCopyData(
        CGImageGetDataProvider(src)));
    if (!data)
        return fail(damaged, err, err_len);
    CGColorSpaceRef space = CGImageGetColorSpace(src);
    if (!space)
        return fail("not a supported pixel layout", err, err_len);

    struct tiff_info info, *tiff = NULL;
    if (!strcmp(format, "TIFF")) {
        struct source data_source = {
            (__bridge void *)file, file.length, read_data,
        };
        if (tiff_info_read(&data_source, &info) &&
            info.w == CGImageGetWidth(src) && info.h == CGImageGetHeight(src))
            tiff = &info;
        const char *problem = tiff_problem(tiff, src);
        if (problem)
            return fail(problem, err, err_len);
        if (info.samples > (int)CGColorSpaceGetNumberOfComponents(space) + 1)
            *note = "more channels not shown";
    }

    struct image *img;
    struct layout lay;
    CGColorSpaceModel model = CGColorSpaceGetModel(space);
    if (model == kCGColorSpaceModelRGB ||
        model == kCGColorSpaceModelMonochrome) {
        bool known = get_layout(src, data.length, &lay);
        if (known && tiff) {
            // ImageIO doesn't tell that 0 is white if there is alpha, and
            // claims it for gray in old Deflate compression.
            lay.inverted = tiff->photometric == 0;
            known = !lay.inverted || !lay.is_float;
        }
        if (!known)
            return fail("not a supported pixel layout", err, err_len);
        img = copy_pixels(&lay, data.bytes);
        if (!img)
            return fail("out of memory", err, err_len);
    } else if (model == kCGColorSpaceModelIndexed) {
        img = load_palette(src, data, tiff, err, err_len);
        if (!img)
            return NULL;
    } else {
        img = convert(src, data, err, err_len);
        if (!img)
            return NULL;
        *note = "converted to RGB";
    }

    // If all pixels of a PNG with 8 bits are transparent, ImageIO returns black
    // instead of their colors.
    if (img->depth == DEPTH_U8 && is_png(file.bytes, file.length) &&
        all_zero(img) && !reload_png(img, file)) {
        image_free(img);
        return fail(damaged, err, err_len);
    }

    int orientation = [props[(id)kCGImagePropertyOrientation] intValue];
    if (orientation >= 2 && orientation <= 8) {
        img = image_orient(img, orientation);
        if (!img)
            return fail("out of memory", err, err_len);
    }
    return img;
}

struct image *decode_imageio(const void *data, size_t size, const char **note,
                             char *err, size_t err_len)
{
    *note = NULL;
    const char *problem = png_problem(data, size);
    if (!problem && size >= 2 && !memcmp(data, "BM", 2))
        problem = bmp_problem(data, size);
    if (problem)
        return fail(problem, err, err_len);
    // Nothing may use data after this returns.
    @autoreleasepool {
        NSData *file = [[NSData alloc] initWithBytesNoCopy:(void *)data
                                                    length:size
                                              freeWhenDone:NO];
        return decode(file, note, err, err_len);
    }
}
