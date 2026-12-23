#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_ONLY_PNG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "stb_image.h"
#pragma clang diagnostic pop

#include "decode_imageio.h"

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

// ImageIO invents the missing pixels without telling. So check that all chunks
// up to the last one are there, but not what is in them.
static bool png_is_cut_off(const uint8_t *data, size_t size)
{
    if (!is_png(data, size))
        return false;
    for (size_t pos = 8; size - pos >= 12;) {
        const uint8_t *p = data + pos;
        size_t len = (size_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
        if (len > size - pos - 12)
            return true;
        if (!memcmp(p + 4, "IEND", 4))
            return false;
        pos += len + 12;
    }
    return true;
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

// Numbers of colors in a palette, which are the stored RGB values.
static struct image *copy_palette(const struct layout *lay, const uint8_t *src,
                                  CGColorSpaceRef space, char *err,
                                  size_t err_len)
{
    uint8_t colors[256 * 3];
    size_t count = CGColorSpaceGetColorTableCount(space);
    if (count > 256)
        return fail("not a supported pixel layout", err, err_len);
    CGColorSpaceGetColorTable(space, colors);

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

    // Drawing src itself would decode it again, and not report errors.
    id provider = CFBridgingRelease(CGDataProviderCreateWithCFData(
        (__bridge CFDataRef)data));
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
    id space = CFBridgingRelease(CGColorSpaceCreateWithName(
        kCGColorSpaceSRGB));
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

static struct image *decode(NSData *file, bool *converted, char *err,
                            size_t err_len)
{
    NSDictionary *options = @{
        (id)kCGImageSourceShouldAllowFloat: @YES,
        (id)kCGImageSourceShouldCache: @NO,
    };
    CFDictionaryRef cf_options = (__bridge CFDictionaryRef)options;
    id holder = CFBridgingRelease(CGImageSourceCreateWithData(
        (__bridge CFDataRef)file, cf_options));
    CGImageSourceRef source = (__bridge CGImageSourceRef)holder;
    if (!source || !CGImageSourceGetType(source))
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
    // tells it from a TIFF where it is 255. The white of a BMP with 5 bits per
    // channel is 248, and signed values of a TIFF are read as unsigned.
    NSData *data = CFBridgingRelease(CGDataProviderCopyData(
        CGImageGetDataProvider(src)));
    if (!data)
        return fail(damaged, err, err_len);

    struct image *img;
    struct layout lay;
    CGColorSpaceRef space = CGImageGetColorSpace(src);
    CGColorSpaceModel model = CGColorSpaceGetModel(space);
    bool indexed = model == kCGColorSpaceModelIndexed &&
        CGColorSpaceGetModel(CGColorSpaceGetBaseColorSpace(space)) ==
        kCGColorSpaceModelRGB;
    if (!space) {
        return fail("not a supported pixel layout", err, err_len);
    } else if (model == kCGColorSpaceModelRGB ||
               model == kCGColorSpaceModelMonochrome) {
        if (!get_layout(src, data.length, &lay))
            return fail("not a supported pixel layout", err, err_len);
        img = copy_pixels(&lay, data.bytes);
        if (!img)
            return fail("out of memory", err, err_len);
    } else if (indexed) {
        if (!get_layout(src, data.length, &lay) || lay.bits != 8 ||
            lay.values != 1 || lay.inverted || CGImageGetDecode(src))
            return fail("not a supported pixel layout", err, err_len);
        img = copy_palette(&lay, data.bytes, space, err, err_len);
        if (!img)
            return NULL;
    } else {
        img = convert(src, data, err, err_len);
        if (!img)
            return NULL;
        *converted = true;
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

struct image *decode_imageio(const void *data, size_t size, bool *converted,
                             char *err, size_t err_len)
{
    *converted = false;
    if (png_is_cut_off(data, size))
        return fail("the file is cut off", err, err_len);
    // Nothing may use data after this returns.
    @autoreleasepool {
        NSData *file = [[NSData alloc] initWithBytesNoCopy:(void *)data
                                                    length:size
                                              freeWhenDone:NO];
        return decode(file, converted, err, err_len);
    }
}
