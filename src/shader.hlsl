cbuffer constants : register(b0) {
    float4 dst;     // left, top, right, bottom in clip space
    float4 src;     // the same in texels
    float4 color;   // ps_solid; for ps_text only the alpha of the box
    int channel;    // 0: RGB, 1-4: only R, G, B or A
    int is_linear;  // needs the sRGB curve
    int nearest;
    int pad;
};

Texture2D tex : register(t0);
SamplerState samp : register(s0);

struct vertex {
    float4 pos : SV_Position;
    float2 texel : TEXCOORD;
};

vertex vs_quad(uint id : SV_VertexID)
{
    float2 t = float2(id & 1, id >> 1);
    vertex v;
    v.pos = float4(lerp(dst.xy, dst.zw, t), 0, 1);
    v.texel = lerp(src.xy, src.zw, t);
    return v;
}

float3 srgb_encode(float3 c)
{
    c = saturate(c);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

float4 ps_image(vertex v) : SV_Target
{
    float2 size;
    tex.GetDimensions(size.x, size.y);

    // Must be outside of any branch, because it uses derivatives.
    float4 c = tex.Sample(samp, v.texel / size);
    if (any(v.texel < 0) || any(v.texel >= size))
        return float4(0.12, 0.12, 0.12, 1);
    if (nearest)
        c = tex.Load(int3(v.texel, 0));

    if (is_linear)
        c.rgb = srgb_encode(c.rgb);
    if (channel)
        c.rgb = c[channel - 1];
    return float4(c.rgb, 1);
}

// Overlapping channels add up, so that all three together are white. The
// texture has one texel per bin with the height of each channel.
float4 ps_histogram(vertex v) : SV_Target
{
    float4 c = tex.Load(int3(v.texel.x, 0, 0)) > 1 - v.texel.y ? 0.8 : 0;
    if (channel)
        c.rgb = c[channel - 1];
    return float4(c.rgb, max(max(c.r, max(c.g, c.b)), 0.8));
}

// Text is drawn over a translucent black box.
float4 ps_text(vertex v) : SV_Target
{
    float3 c = tex.Load(int3(v.texel, 0)).rgb;
    return float4(c, max(max(c.r, max(c.g, c.b)), color.a));
}

float4 ps_solid(vertex v) : SV_Target
{
    return color;
}
