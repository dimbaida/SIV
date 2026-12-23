#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>

#include <math.h>

#include "text.h"

#define PADDING 4 // in points

// Longer text is cut off. The size is in pixels, and enough for any screen.
#define MAX_CHARS 4095
#define MAX_W 8192
#define MAX_H 2048

static id make_color(uint32_t rgb)
{
    return CFBridgingRelease(CGColorCreateSRGB((rgb >> 16 & 255) / 255.0,
                                               (rgb >> 8 & 255) / 255.0,
                                               (rgb & 255) / 255.0, 1));
}

@implementation SivText {
    id<MTLDevice> _device;
    id _font, _first, _rest; // the font and the colors of the lines
    NSString *_str;
    double _scale;
    id<MTLTexture> _tex;
}

- (instancetype)initWithDevice:(id<MTLDevice>)device
                          font:(NSString *)font
                          size:(double)size
                         first:(uint32_t)first
                          rest:(uint32_t)rest
{
    self = [super init];
    if (self) {
        _device = device;
        _font = CFBridgingRelease(
            font ? CTFontCreateWithName((__bridge CFStringRef)font, size, NULL)
                 : CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size,
                                                 NULL));
        _first = make_color(first);
        _rest = make_color(rest);
    }
    return self;
}

- (id<MTLTexture>)textureFor:(NSString *)str scale:(double)scale
{
    if (!_tex || scale != _scale || ![str isEqualToString:_str]) {
        _str = [str copy];
        _scale = scale;
        _tex = [self draw];
    }
    return _tex;
}

- (id<MTLTexture>)draw
{
    NSString *str = _str;
    if (str.length > MAX_CHARS) {
        // Not in the middle of a character.
        NSRange last = [str rangeOfComposedCharacterSequenceAtIndex:MAX_CHARS];
        str = [str substringToIndex:last.location];
    }

    int pad = (int)(PADDING * _scale);
    int w = 0, h = pad;
    NSMutableArray *lines = [NSMutableArray array];
    NSMutableArray<NSNumber *> *baselines = [NSMutableArray array];
    CTFontRef font = (__bridge CTFontRef)_font;
    for (NSString *part in [str componentsSeparatedByString:@"\n"]) {
        if (h >= MAX_H)
            break;
        NSDictionary *attributes = @{
            (id)kCTFontAttributeName: _font,
            (id)kCTForegroundColorAttributeName: lines.count ? _rest : _first,
        };
        NSAttributedString *text = [[NSAttributedString alloc]
            initWithString:part attributes:attributes];
        id line = CFBridgingRelease(CTLineCreateWithAttributedString(
            (__bridge CFAttributedStringRef)text));
        // Other scripts come from other fonts, which can be higher.
        CGFloat ascent = 0, descent = 0;
        double width = CTLineGetTypographicBounds((__bridge CTLineRef)line,
                                                  &ascent, &descent, NULL);
        ascent = MAX(ascent, CTFontGetAscent(font));
        descent = MAX(descent, CTFontGetDescent(font));

        // Whole pixels, so that it is sharp.
        [lines addObject:line];
        [baselines addObject:@(h + (int)round(ascent * _scale))];
        w = MAX(w, (int)ceil(MIN(width * _scale, MAX_W)));
        h += (int)ceil((ascent + descent) * _scale);
    }
    w = MIN(w + pad * 2, MAX_W);
    h = MIN(h + pad, MAX_H);

    // The memory starts out as transparent black.
    id space = CFBridgingRelease(CGColorSpaceCreateWithName(
        kCGColorSpaceSRGB));
    id holder = CFBridgingRelease(CGBitmapContextCreate(
        NULL, w, h, 8, 0, (__bridge CGColorSpaceRef)space,
        (CGBitmapInfo)kCGImageAlphaPremultipliedFirst |
            kCGBitmapByteOrder32Little));
    CGContextRef context = (__bridge CGContextRef)holder;
    if (!context)
        return nil;
    CGContextSetShouldSmoothFonts(context, false);
    CGContextScaleCTM(context, _scale, _scale);
    for (NSUInteger n = 0; n < lines.count; n++) {
        CGContextSetTextPosition(context, pad / _scale,
                                 (h - baselines[n].intValue) / _scale);
        CTLineDraw((__bridge CTLineRef)lines[n], context);
    }
    CGContextFlush(context);

    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:w
                                    height:h
                                 mipmapped:NO];
    desc.storageMode = MTLStorageModeShared;
    id<MTLTexture> tex = [_device newTextureWithDescriptor:desc];
    [tex replaceRegion:MTLRegionMake2D(0, 0, w, h)
           mipmapLevel:0
             withBytes:CGBitmapContextGetData(context)
           bytesPerRow:CGBitmapContextGetBytesPerRow(context)];
    return tex;
}

@end
