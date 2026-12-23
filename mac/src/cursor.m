#include <string.h>

#include "cursor.h"
#include "panel.h"

// Has center * 2 + 1 points in each direction. The cross is around the pixel
// right and below of point center/center, at any scale.
static NSBitmapImageRep *draw_cross(int center, int scale)
{
    int points = center * 2 + 1, size = points * scale;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        NULL, size, size, 8, 0, space,
        (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!ctx)
        return nil;
    // From there, with y downwards.
    CGContextTranslateCTM(ctx, center * scale, size - center * scale);
    CGContextScaleCTM(ctx, 1, -1);

    struct rect rects[CURSOR_RECTS];
    cursor_rects(96 * scale, rects);
    for (int n = 0; n < CURSOR_RECTS; n++) {
        struct rect r = rects[n];
        CGRect rect = CGRectMake(r.left, r.top, r.right - r.left,
                                 r.bottom - r.top);
        CGContextSetRGBFillColor(ctx, 0, 0, 0, 1);
        CGContextFillRect(ctx, CGRectInset(rect, -1, -1));
        CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
        CGContextFillRect(ctx, rect);
    }

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (!img)
        return nil;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    CGImageRelease(img);
    rep.size = NSMakeSize(points, points);
    return rep;
}

NSCursor *cursor_create(void)
{
    struct rect rects[CURSOR_RECTS];
    cursor_rects(96, rects);
    int center = rects[4].right + 1; // with the edge
    NSImage *image = [[NSImage alloc]
        initWithSize:NSMakeSize(center * 2 + 1, center * 2 + 1)];
    for (int scale = 1; scale <= 2; scale++) {
        NSBitmapImageRep *rep = draw_cross(center, scale);
        if (!rep)
            return NSCursor.crosshairCursor;
        [image addRepresentation:rep];
    }
    // A whole number, to be the corner of a pixel at any scale.
    return [[NSCursor alloc] initWithImage:image
                                   hotSpot:NSMakePoint(center, center)];
}

NSCursor *cursor_create_empty(void)
{
    // With a transparent pixel, because an image without any isn't valid.
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL
                      pixelsWide:1
                      pixelsHigh:1
                   bitsPerSample:8
                 samplesPerPixel:4
                        hasAlpha:YES
                        isPlanar:NO
                  colorSpaceName:NSDeviceRGBColorSpace
                     bytesPerRow:4
                    bitsPerPixel:32];
    memset(rep.bitmapData, 0, 4);
    NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(1, 1)];
    [image addRepresentation:rep];
    return [[NSCursor alloc] initWithImage:image hotSpot:NSZeroPoint];
}
