#pragma once

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

// A string drawn by Core Text, which handles any script. The first line gets
// its own color.
@interface SivText : NSObject
- (instancetype)initWithDevice:(id<MTLDevice>)device;
// Has the size of the text with padding. Only draws again when something
// changed, and then into a new texture, because the GPU can still be using the
// old one. scale is in pixels per point. Returns nil if out of memory.
- (id<MTLTexture>)textureFor:(NSString *)str scale:(double)scale;
@end
