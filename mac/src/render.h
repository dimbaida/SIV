#pragma once

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdbool.h>

#include "image.h"

// Positions are in window pixels.
struct frame {
    bool show_image;
    int x, y;
    double zoom;
    int channel; // 0: RGB, 1-4: only R, G, B or A
};

@interface SivRender : NSObject
// source is the text of shader.metal. Returns nil and writes err on failure.
- (instancetype)initWithDevice:(id<MTLDevice>)device
                        source:(NSString *)source
                         error:(NSString **)err;
// With mipmaps. Can be called from any thread. Returns nil if out of memory.
- (id<MTLTexture>)upload:(const struct image *)img;
- (void)setImage:(id<MTLTexture>)tex linear:(bool)linear;
// Pixels per point: 2 on a Retina screen.
- (void)setScale:(double)scale;
// label can be empty. target is BGRA8Unorm.
- (void)draw:(const struct frame *)f
       label:(NSString *)label
          to:(id<MTLTexture>)target
          in:(id<MTLCommandBuffer>)commands;
@end
