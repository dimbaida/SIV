#pragma once

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdbool.h>

#include "histogram.h"
#include "image.h"

// Everything visible in the window. Positions are in window pixels.
struct frame {
    bool show_image;
    int x, y;
    double zoom;
    int channel; // 0: RGB, 1-4: only R, G, B or A

    // nil or empty if hidden. The histogram shows the last setHistogram:.
    NSString *label, *info, *histogram, *values;

    // The magnifier is visible if there are values. Shows image pixel px/py
    // for the cursor at cx/cy, and draws the cursor too.
    int px, py;
    int cx, cy;
};

@interface SivRender : NSObject
// source is the text of shader.metal. Returns nil and writes err on failure.
- (instancetype)initWithDevice:(id<MTLDevice>)device
                        source:(NSString *)source
                         error:(NSString **)err;
// With mipmaps. Can be called from any thread. Returns nil if out of memory.
- (id<MTLTexture>)upload:(const struct image *)img;
- (void)setImage:(id<MTLTexture>)tex linear:(bool)linear;
- (void)setHistogram:(const struct histogram *)hist;
// Pixels per point: 2 on a Retina screen.
- (void)setScale:(double)scale;
// target is BGRA8Unorm.
- (void)draw:(const struct frame *)f
          to:(id<MTLTexture>)target
          in:(id<MTLCommandBuffer>)commands;
@end
