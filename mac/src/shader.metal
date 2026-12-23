#include <metal_stdlib>

using namespace metal;

// Layout has to match render.m.
struct constants {
    float4 dst;     // left, top, right, bottom in clip space
    float4 src;     // the same in texels
    float4 color;   // ps_solid; for ps_text only the alpha of the box
    int channel;    // 0: RGB, 1-4: only R, G, B or A
    int is_linear;  // needs the sRGB curve
    int nearest;
};

struct vertex_out {
    float4 pos [[position]];
    float2 texel;
};

vertex vertex_out vs_quad(uint id [[vertex_id]],
                          constant constants &k [[buffer(0)]])
{
    float2 t = float2(id & 1, id >> 1);
    vertex_out v;
    v.pos = float4(mix(k.dst.xy, k.dst.zw, t), 0, 1);
    v.texel = mix(k.src.xy, k.src.zw, t);
    return v;
}

static float3 srgb_encode(float3 c)
{
    c = saturate(c);
    return select(1.055f * pow(c, 1 / 2.4f) - 0.055f, c * 12.92f,
                  c <= 0.0031308f);
}

fragment float4 ps_image(vertex_out v [[stage_in]],
                         constant constants &k [[buffer(0)]],
                         texture2d<float> tex [[texture(0)]],
                         sampler samp [[sampler(0)]])
{
    float2 size = float2(tex.get_width(), tex.get_height());

    // Must be outside of any branch, because it uses derivatives.
    float4 c = tex.sample(samp, v.texel / size);
    if (any(v.texel < 0) || any(v.texel >= size))
        return float4(0.12f, 0.12f, 0.12f, 1);
    if (k.nearest)
        c = tex.read(uint2(v.texel));

    if (k.is_linear)
        c.rgb = srgb_encode(c.rgb);
    if (k.channel)
        c.rgb = c[k.channel - 1];
    return float4(c.rgb, 1);
}

// Overlapping channels add up, so that all three together are white. The
// texture has one texel per bin with the height of each channel.
fragment float4 ps_histogram(vertex_out v [[stage_in]],
                             constant constants &k [[buffer(0)]],
                             texture2d<float> tex [[texture(0)]])
{
    float4 heights = tex.read(uint2(v.texel.x, 0));
    float4 c = select(float4(0), float4(0.8f), heights > 1 - v.texel.y);
    if (k.channel)
        c.rgb = c[k.channel - 1];
    return float4(c.rgb, max(max(c.r, max(c.g, c.b)), 0.8f));
}

// Text is drawn over a translucent black box.
fragment float4 ps_text(vertex_out v [[stage_in]],
                        constant constants &k [[buffer(0)]],
                        texture2d<float> tex [[texture(0)]])
{
    float3 c = tex.read(uint2(v.texel)).rgb;
    return float4(c, max(max(c.r, max(c.g, c.b)), k.color.a));
}

fragment float4 ps_solid(constant constants &k [[buffer(0)]])
{
    return k.color;
}
