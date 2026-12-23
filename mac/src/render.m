#include <simd/simd.h>

#include "render.h"
#include "text.h"

// Layout has to match shader.metal.
struct constants {
    simd_float4 dst;
    simd_float4 src;
    float box;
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
    id<MTLRenderPipelineState> _image, _text;
    id<MTLSamplerState> _sampler;
    id<MTLTexture> _tex;
    bool _linear;
    double _scale;
    SivText *_label;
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
    _label = [[SivText alloc] initWithDevice:device];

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
    if (!_text) {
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

- (void)draw:(const struct frame *)f
       label:(NSString *)label
          to:(id<MTLTexture>)target
          in:(id<MTLCommandBuffer>)commands
{
    MTLRenderPassDescriptor *pass =
        [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> encoder =
        [commands renderCommandEncoderWithDescriptor:pass];
    [encoder setFragmentSamplerState:_sampler atIndex:0];

    if (f->show_image && _tex) {
        struct constants c = {
            .channel = f->channel,
            .is_linear = _linear,
            .nearest = f->zoom >= 1,
        };
        [encoder setRenderPipelineState:_image];
        [self quad:_tex x:f->x y:f->y zoom:f->zoom constants:c to:target
                in:encoder];
    }
    if (label.length) {
        id<MTLTexture> tex = [_label textureFor:label scale:_scale];
        if (tex) {
            struct constants c = {.box = 0.8f};
            [encoder setRenderPipelineState:_text];
            [self quad:tex x:0 y:0 zoom:1 constants:c to:target in:encoder];
        }
    }
    [encoder endEncoding];
}

// Draws the whole texture with its top left corner at x/y.
- (void)quad:(id<MTLTexture>)tex
           x:(double)x
           y:(double)y
        zoom:(double)zoom
   constants:(struct constants)c
          to:(id<MTLTexture>)target
          in:(id<MTLRenderCommandEncoder>)encoder
{
    double w = target.width, h = target.height;
    c.dst = simd_make_float4(x / w * 2 - 1, 1 - y / h * 2,
                             (x + tex.width * zoom) / w * 2 - 1,
                             1 - (y + tex.height * zoom) / h * 2);
    c.src = simd_make_float4(0, 0, tex.width, tex.height);
    [encoder setVertexBytes:&c length:sizeof(c) atIndex:0];
    [encoder setFragmentBytes:&c length:sizeof(c) atIndex:0];
    [encoder setFragmentTexture:tex atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip
                vertexStart:0
                vertexCount:4];
}

@end
