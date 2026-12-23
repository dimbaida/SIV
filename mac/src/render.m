#include <math.h>
#include <simd/simd.h>

#include "panel.h"
#include "render.h"
#include "text.h"

// Layout has to match shader.metal.
struct constants {
    simd_float4 dst;
    simd_float4 src;
    simd_float4 color;
    int channel, is_linear, nearest;
};

static const MTLPixelFormat formats[] = {
    [DEPTH_U8] = MTLPixelFormatRGBA8Unorm,
    [DEPTH_U16] = MTLPixelFormatRGBA16Unorm,
    [DEPTH_F16] = MTLPixelFormatRGBA16Float,
    [DEPTH_F32] = MTLPixelFormatRGBA32Float,
};

@implementation SivRender {
    id<MTLDevice> _device;
    // Not the one for drawing, which would have to wait for uploads.
    id<MTLCommandQueue> _uploads;
    id<MTLRenderPipelineState> _image, _text, _solid, _histogram;
    id<MTLSamplerState> _sampler;
    id<MTLTexture> _tex;
    bool _linear;
    id<MTLTexture> _bins; // the heights of the histogram
    double _scale;
    SivText *_label, *_info, *_values, *_counts;

    // Only while drawing.
    id<MTLRenderCommandEncoder> _encoder;
    int _w, _h; // of the target
}

- (instancetype)initWithDevice:(id<MTLDevice>)device
                        source:(NSString *)source
                         error:(NSString **)err
{
    self = [super init];
    if (!self)
        return nil;
    _device = device;
    _scale = 1;
    _label = [[SivText alloc] initWithDevice:device font:nil size:13
                                       first:0x5ae65a rest:0xc8c8c8];
    _info = [[SivText alloc] initWithDevice:device font:@"Menlo" size:12
                                      first:0xc8c8c8 rest:0xc8c8c8];
    _values = [[SivText alloc] initWithDevice:device font:@"Menlo" size:13
                                        first:0xffffff rest:0xc8c8c8];
    _counts = [[SivText alloc] initWithDevice:device font:@"Menlo" size:12
                                        first:0xffffff rest:0xc8c8c8];

    // Otherwise, the result for NaN is undefined. It should be black.
    MTLCompileOptions *options = [[MTLCompileOptions alloc] init];
    options.fastMathEnabled = NO;
    NSError *error;
    id<MTLLibrary> library = [device newLibraryWithSource:source
                                                  options:options
                                                    error:&error];
    if (library)
        _image = [self pipeline:@"ps_image" from:library error:&error];
    if (_image)
        _text = [self pipeline:@"ps_text" from:library error:&error];
    if (_text)
        _solid = [self pipeline:@"ps_solid" from:library error:&error];
    if (_solid)
        _histogram = [self pipeline:@"ps_histogram" from:library error:&error];
    if (!_histogram) {
        *err = error.localizedDescription ?: @"the shader is incomplete";
        return nil;
    }

    // Clamps to the edge by default.
    MTLSamplerDescriptor *sampler = [[MTLSamplerDescriptor alloc] init];
    sampler.minFilter = MTLSamplerMinMagFilterLinear;
    sampler.magFilter = MTLSamplerMinMagFilterLinear;
    sampler.mipFilter = MTLSamplerMipFilterLinear;
    _sampler = [device newSamplerStateWithDescriptor:sampler];
    _uploads = [device newCommandQueue];
    if (!_sampler || !_uploads) {
        *err = @"Metal is out of memory";
        return nil;
    }
    return self;
}

- (id<MTLRenderPipelineState>)pipeline:(NSString *)name
                                  from:(id<MTLLibrary>)library
                                 error:(NSError **)error
{
    MTLRenderPipelineDescriptor *desc =
        [[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction = [library newFunctionWithName:@"vs_quad"];
    desc.fragmentFunction = [library newFunctionWithName:name];
    if (!desc.vertexFunction || !desc.fragmentFunction)
        return nil;

    // Premultiplied alpha.
    MTLRenderPipelineColorAttachmentDescriptor *color =
        desc.colorAttachments[0];
    color.pixelFormat = MTLPixelFormatBGRA8Unorm;
    color.blendingEnabled = YES;
    color.sourceRGBBlendFactor = MTLBlendFactorOne;
    color.sourceAlphaBlendFactor = MTLBlendFactorOne;
    color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    return [_device newRenderPipelineStateWithDescriptor:desc error:error];
}

- (id<MTLTexture>)upload:(const struct image *)img
{
    // The loader thread has no pool of its own.
    @autoreleasepool {
        MTLTextureDescriptor *desc = [MTLTextureDescriptor
            texture2DDescriptorWithPixelFormat:formats[img->depth]
                                         width:img->w
                                        height:img->h
                                     mipmapped:YES];
        desc.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [_device newTextureWithDescriptor:desc];
        if (!tex)
            return nil;
        [tex replaceRegion:MTLRegionMake2D(0, 0, img->w, img->h)
               mipmapLevel:0
                 withBytes:img->pixels
               bytesPerRow:img->w * image_pixel_size(img)];
        // A single pixel has none, and asking for them is an error.
        if (tex.mipmapLevelCount == 1)
            return tex;

        id<MTLCommandBuffer> commands = [_uploads commandBuffer];
        id<MTLBlitCommandEncoder> encoder = [commands blitCommandEncoder];
        [encoder generateMipmapsForTexture:tex];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        // Also not the case without a command buffer.
        if (commands.status != MTLCommandBufferStatusCompleted)
            return nil;
        return tex;
    }
}

- (void)setImage:(id<MTLTexture>)tex linear:(bool)linear
{
    _tex = tex;
    _linear = linear;
}

- (void)setScale:(double)scale
{
    _scale = scale;
}

- (void)setHistogram:(const struct histogram *)hist
{
    float heights[HIST_BINS][4];
    histogram_heights(hist, heights);
    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float
                                     width:HIST_BINS
                                    height:1
                                 mipmapped:NO];
    desc.storageMode = MTLStorageModeShared;
    // Always a new one, because the GPU can still be using the old one.
    _bins = [_device newTextureWithDescriptor:desc];
    [_bins replaceRegion:MTLRegionMake2D(0, 0, HIST_BINS, 1)
             mipmapLevel:0
               withBytes:heights
             bytesPerRow:sizeof(heights)];
}

- (void)draw:(const struct frame *)f
          to:(id<MTLTexture>)target
          in:(id<MTLCommandBuffer>)commands
{
    MTLRenderPassDescriptor *pass =
        [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    _encoder = [commands renderCommandEncoderWithDescriptor:pass];
    [_encoder setFragmentSamplerState:_sampler atIndex:0];

    _w = (int)target.width;
    _h = (int)target.height;
    if (f->show_image && _tex) {
        struct constants c = {
            .src = simd_make_float4(0, 0, _tex.width, _tex.height),
            .channel = f->channel,
            .is_linear = _linear,
            .nearest = f->zoom >= 1,
        };
        [self quad:_image texture:_tex x:f->x y:f->y w:_tex.width * f->zoom
                 h:_tex.height * f->zoom constants:c];
    }
    if (f->label.length)
        [self text:[_label textureFor:f->label scale:_scale] x:0 y:0 box:0.8f];
    if (f->info.length) {
        id<MTLTexture> text = [_info textureFor:f->info scale:_scale];
        [self text:text x:MAX(_w - (int)text.width, 0) y:0 box:0.8f];
    }
    if (f->histogram.length)
        [self drawHistogram:f];
    if (f->values.length && f->show_image && _tex)
        [self drawMagnifier:f];
    [_encoder endEncoding];
    _encoder = nil;
}

- (int)dpi
{
    return (int)lround(96 * _scale);
}

- (void)drawHistogram:(const struct frame *)f
{
    id<MTLTexture> text = [_counts textureFor:f->histogram scale:_scale];
    struct rect bars = histogram_rect([self dpi], _h);
    [self text:text x:bars.left y:bars.top - (int)text.height box:0.8f];
    if (!_bins)
        return;
    struct constants c = {
        .src = simd_make_float4(0, 0, HIST_BINS, 1),
        .channel = f->channel,
    };
    [self quad:_histogram texture:_bins rect:bars constants:c];
}

- (void)drawMagnifier:(const struct frame *)f
{
    // Without memory for the text, its size is 0.
    id<MTLTexture> text = [_values textureFor:f->values scale:_scale];
    struct magnifier m;
    magnifier_layout(&m, [self dpi], _w, _h, f->cx, f->cy, (int)text.width,
                     (int)text.height);
    [self solid:&m.back[0]];
    [self solid:&m.back[1]];
    [self text:text x:m.text.left y:m.text.top box:0];

    int half = MAG_PIXELS / 2;
    struct constants c = {
        .src = simd_make_float4(f->px - half, f->py - half, f->px + half + 1,
                                f->py + half + 1),
        .channel = f->channel,
        .is_linear = _linear,
        .nearest = 1,
    };
    [self quad:_image texture:_tex rect:m.pixels constants:c];

    for (size_t n = 0; n < sizeof(m.front) / sizeof(*m.front); n++)
        [self solid:&m.front[n]];
}

// box is the opacity of the black background. tex can be nil.
- (void)text:(id<MTLTexture>)tex x:(int)x y:(int)y box:(float)box
{
    if (!tex)
        return;
    struct constants c = {
        .src = simd_make_float4(0, 0, tex.width, tex.height),
        .color = simd_make_float4(0, 0, 0, box),
    };
    [self quad:_text texture:tex x:x y:y w:tex.width h:tex.height constants:c];
}

- (void)solid:(const struct shape *)s
{
    // Premultiplied alpha.
    float g = s->gray * s->alpha;
    struct constants c = {.color = simd_make_float4(g, g, g, s->alpha)};
    [self quad:_solid texture:nil rect:s->rect constants:c];
}

- (void)quad:(id<MTLRenderPipelineState>)pipeline
     texture:(id<MTLTexture>)tex
        rect:(struct rect)r
   constants:(struct constants)c
{
    [self quad:pipeline texture:tex x:r.left y:r.top w:r.right - r.left
             h:r.bottom - r.top constants:c];
}

- (void)quad:(id<MTLRenderPipelineState>)pipeline
     texture:(id<MTLTexture>)tex
           x:(double)x
           y:(double)y
           w:(double)w
           h:(double)h
   constants:(struct constants)c
{
    c.dst = simd_make_float4(x / _w * 2 - 1, 1 - y / _h * 2,
                             (x + w) / _w * 2 - 1, 1 - (y + h) / _h * 2);
    [_encoder setRenderPipelineState:pipeline];
    [_encoder setVertexBytes:&c length:sizeof(c) atIndex:0];
    [_encoder setFragmentBytes:&c length:sizeof(c) atIndex:0];
    [_encoder setFragmentTexture:tex atIndex:0];
    [_encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip
                 vertexStart:0
                 vertexCount:4];
}

@end
