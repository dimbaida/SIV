#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "decode_imageio.h"
#include "describe.h"
#include "icc.h"
#include "image.h"
#include "image_load.h"
#include "info.h"
#include "profile.h"
#include "tiff_info.h"

static bool read_file(void *user, uint64_t pos, void *dst, size_t len)
{
    ssize_t got = pread(*(int *)user, dst, len, (off_t)pos);
    return got >= 0 && (size_t)got == len;
}

static struct date modified_date(const struct stat *st)
{
    struct tm t;
    if (!localtime_r(&st->st_mtime, &t))
        return (struct date){0};
    return (struct date){t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                         t.tm_min, t.tm_sec};
}

// Text that is too long is cut off after a whole character.
static void describe_copy(char *dst, size_t len, const char *src)
{
    size_t size = strlen(src);
    if (size >= len) {
        size = len - 1;
        while (size && (src[size] & 0xc0) == 0x80)
            size--;
    }
    memcpy(dst, src, size);
    dst[size] = 0;
}

// nil if missing or not a number. Some EXIF tags contain more than one.
static NSNumber *get_number(NSDictionary *props, CFStringRef key)
{
    id v = props[(__bridge id)key];
    if ([v isKindOfClass:NSArray.class])
        v = [v firstObject];
    return [v isKindOfClass:NSNumber.class] ? v : nil;
}

// Doesn't change dst if missing or not text.
static void copy_text(char *dst, size_t len, NSDictionary *props,
                      CFStringRef key)
{
    id v = props[(__bridge id)key];
    const char *str = [v isKindOfClass:NSString.class] ? [v UTF8String] : NULL;
    if (str)
        describe_copy(dst, len, str);
}

// What ImageIO returns, for example "8 bits per channel, RGB + alpha".
static void read_pixel_format(NSDictionary *props, struct system_info *info)
{
    int bits = get_number(props, kCGImagePropertyDepth).intValue;
    NSString *model = props[(id)kCGImagePropertyColorModel];
    info->is_float = get_number(props, kCGImagePropertyIsFloat).boolValue;
    if (bits < 1 || !model)
        return;
    // The size of an index into a palette. The colors in it have 8 bits.
    if (bits < 8 && [model isEqual:(id)kCGImagePropertyColorModelRGB])
        bits = 8;
    if ([model isEqual:(id)kCGImagePropertyColorModelGray])
        model = @"gray";
    bool alpha = get_number(props, kCGImagePropertyHasAlpha).boolValue;
    NSString *str = [NSString stringWithFormat:@"%d bit%s per channel, %@%s%s",
        bits, bits == 1 ? "" : "s", model, alpha ? " + alpha" : "",
        info->is_float ? ", float" : ""];
    describe_copy(info->pixel_format, sizeof(info->pixel_format),
                  str.UTF8String);
}

static void read_density(NSDictionary *props, NSDictionary *tiff,
                         struct system_info *info)
{
    // ImageIO ignores that the unit can be unknown, and makes up a value that
    // is missing or 0. These tags are also in the EXIF data of a JPG.
    NSNumber *x = get_number(tiff, kCGImagePropertyTIFFXResolution);
    NSNumber *y = get_number(tiff, kCGImagePropertyTIFFYResolution);
    NSNumber *unit = get_number(tiff, kCGImagePropertyTIFFResolutionUnit);
    // 2 is an inch, also without the tag, and 3 is a centimeter.
    bool known = !unit || unit.intValue == 2 || unit.intValue == 3;
    if ((x || y) && !(known && x.doubleValue > 0 && y.doubleValue > 0))
        return;
    info->dpi_x = get_number(props, kCGImagePropertyDPIWidth).doubleValue;
    info->dpi_y = get_number(props, kCGImagePropertyDPIHeight).doubleValue;
}

static void read_photo(NSDictionary *props, NSDictionary *tiff,
                       struct system_info *info)
{
    NSDictionary *exif = props[(id)kCGImagePropertyExifDictionary];
    NSDictionary *png = props[(id)kCGImagePropertyPNGDictionary];
    info->exif_space = get_number(exif, kCGImagePropertyExifColorSpace)
        .intValue;
    copy_text(info->camera, sizeof(info->camera), tiff,
              kCGImagePropertyTIFFModel);
    info->exposure = get_number(exif, kCGImagePropertyExifExposureTime)
        .doubleValue;
    info->aperture = get_number(exif, kCGImagePropertyExifFNumber).doubleValue;
    info->iso = get_number(exif, kCGImagePropertyExifISOSpeedRatings)
        .doubleValue;
    info->focal = get_number(exif, kCGImagePropertyExifFocalLength)
        .doubleValue;
    copy_text(info->taken, sizeof(info->taken), exif,
              kCGImagePropertyExifDateTimeOriginal);
    copy_text(info->software, sizeof(info->software), png,
              kCGImagePropertyPNGSoftware);
    copy_text(info->software, sizeof(info->software), tiff,
              kCGImagePropertyTIFFSoftware);
}

// ImageIO also makes up color profiles, so none of its properties about them
// are used.
static void read_props(NSDictionary *props, struct system_info *info)
{
    NSDictionary *tiff = props[(id)kCGImagePropertyTIFFDictionary];
    info->w = get_number(props, kCGImagePropertyPixelWidth).longLongValue;
    info->h = get_number(props, kCGImagePropertyPixelHeight).longLongValue;
    info->orientation = get_number(props, kCGImagePropertyOrientation)
        .intValue;
    info->compression = get_number(tiff, kCGImagePropertyTIFFCompression)
        .intValue;
    NSNumber *photometric = get_number(
        tiff, kCGImagePropertyTIFFPhotometricInterpretation);
    info->photometric = photometric ? photometric.intValue : -1;
    read_pixel_format(props, info);
    read_density(props, tiff, info);
    read_photo(props, tiff, info);
}

// The whole file for ImageIO, which then only reads the headers. It would read
// all of a file through the callbacks of a CGDataProvider, and fail with more
// than 2 GB. nil if it is empty.
static NSData *map_file(int f, size_t size)
{
    // If the file becomes shorter meanwhile, the rest is 0 instead of a crash.
    void *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE | MAP_RESILIENT_MEDIA,
                      f, 0);
    if (data == MAP_FAILED)
        return nil;
    // ImageIO may keep it for longer than this file uses it.
    return [[NSData alloc] initWithBytesNoCopy:data length:size
        deallocator:^(void *bytes, NSUInteger length) {
            munmap(bytes, length);
        }];
}

// Returns false if ImageIO doesn't recognize the file.
static bool read_imageio(int f, const struct source *src,
                         struct system_info *info)
{
    NSData *file = map_file(f, src->size);
    if (!file)
        return false;
    NSDictionary *options = @{(id)kCGImageSourceShouldCache: @NO};
    CFDictionaryRef cf_options = (__bridge CFDictionaryRef)options;
    NS_VALID_UNTIL_END_OF_SCOPE
    id holder = CFBridgingRelease(CGImageSourceCreateWithData(
        (__bridge CFDataRef)file, cf_options));
    CGImageSourceRef source = (__bridge CGImageSourceRef)holder;
    if (!source || !CGImageSourceGetType(source))
        return false;

    const char *format = imageio_format(source);
    info->format = format ? format : "other";
    info->frames = (int)CGImageSourceGetCount(source);
    read_props(CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(
                   source, 0, cf_options)), info);

    if (!strcmp(info->format, "TIFF")) {
        struct tiff_info tiff;
        // ImageIO has no TIFF properties for a BigTIFF.
        if (tiff_info_read(src, &tiff)) {
            info->compression = tiff.compression;
            info->photometric = tiff.photometric;
            info->planar = tiff.separate;
        }
        info->predictor = tiff.predictor;
        info->tiled = tiff.tiled;
    }
    size_t size;
    void *profile = profile_read(src, &size);
    if (profile)
        icc_parse(&info->icc, profile, size);
    free(profile);
    return true;
}

NSString *info_read(NSString *path)
{
    char text[3 * 4096], err[256];
    @autoreleasepool {
        struct stat st;
        const char *name = path.fileSystemRepresentation;
        int f = image_open(name, &st, err, sizeof(err));
        if (f < 0) {
            describe_error(err, text, sizeof(text));
        } else {
            struct source src = {&f, (uint64_t)st.st_size, read_file};
            struct date modified = modified_date(&st);
            enum image_format format = image_format(name);
            if (format == FORMAT_NONE || format == FORMAT_SYSTEM) {
                struct system_info info = {.photometric = -1};
                bool ok = read_imageio(f, &src, &info);
                describe_system(ok ? &info : NULL, &src, &modified, text,
                                sizeof(text));
            } else {
                describe_image(format, &src, &modified, text, sizeof(text));
            }
            close(f);
        }
    }
    // Always valid UTF-8, so this is never nil.
    return @(text);
}
