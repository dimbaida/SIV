#pragma once

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdint.h>

// A string drawn by Core Text, which handles any script. The first line gets
// its own color.
@interface SivText : NSObject
// font is nil for the font of the system. size is in points, and the colors of
// the first line and the rest are 0xRRGGBB.
- (instancetype)initWithDevice:(id<MTLDevice>)device
                          font:(NSString *)font
                          size:(double)size
                         first:(uint32_t)first
                          rest:(uint32_t)rest;
// Has the size of the text with padding. Only draws again when something
// changed, and then into a new texture, because the GPU can still be using the
// old one. scale is in pixels per point. Returns nil if out of memory.
- (id<MTLTexture>)textureFor:(NSString *)str scale:(double)scale;
@end
