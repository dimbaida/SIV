#define COBJMACROS
#include <stdlib.h>
#include <string.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>

#include "panel.h"
#include "render.h"

#include "ps_histogram.h"
#include "ps_image.h"
#include "ps_solid.h"
#include "ps_text.h"
#include "vs_quad.h"

#define UPLOAD_MAX ((size_t)512 << 20)

#define SAFE_RELEASE(type, p) \
    do { if (p) type##_Release(p); (p) = NULL; } while (0)

// Layout has to match shader.hlsl.
struct constants {
    float dst[4];
    float src[4];
    float color[4];
    int channel, is_linear, nearest, pad;
};

// A string drawn by GDI, which handles any script and is only redrawn when
// the string changes.
struct text {
    HDC dc;
    HFONT font;
    DWORD *bits;
    wchar_t str[4096];
    int max_w, max_h; // size of bits and tex
    int w, h;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
};

struct render {
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IDXGISwapChain *swap;
    ID3D11RenderTargetView *target;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps_image, *ps_text, *ps_solid, *ps_histogram;
    ID3D11SamplerState *sampler;
    ID3D11BlendState *blend;
    ID3D11Buffer *cbuf;
    int w, h, dpi;

    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    int img_w, img_h;
    bool is_linear;

    ID3D11Texture2D *hist_tex;
    ID3D11ShaderResourceView *hist_srv;

    struct text label, info, values, hist_text;
};

static const DXGI_FORMAT formats[] = {
    [DEPTH_U8] = DXGI_FORMAT_R8G8B8A8_UNORM,
    [DEPTH_U16] = DXGI_FORMAT_R16G16B16A16_UNORM,
    [DEPTH_F16] = DXGI_FORMAT_R16G16B16A16_FLOAT,
    [DEPTH_F32] = DXGI_FORMAT_R32G32B32A32_FLOAT,
};

static bool text_create(struct render *r, struct text *t, int max_w, int max_h)
{
    t->max_w = max_w;
    t->max_h = max_h;
    BITMAPINFO bi = {
        .bmiHeader = {
            .biSize = sizeof(bi.bmiHeader),
            .biWidth = max_w,
            .biHeight = -max_h,
            .biPlanes = 1,
            .biBitCount = 32,
        },
    };
    t->dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(t->dc, &bi, DIB_RGB_COLORS,
                                   (void **)&t->bits, NULL, 0);
    if (!t->dc || !bmp)
        return false;
    SelectObject(t->dc, bmp);
    SetBkMode(t->dc, TRANSPARENT);

    D3D11_TEXTURE2D_DESC desc = {
        .Width = max_w,
        .Height = max_h,
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
        .SampleDesc.Count = 1,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
    };
    return SUCCEEDED(ID3D11Device_CreateTexture2D(r->dev, &desc, NULL,
                                                  &t->tex)) &&
           SUCCEEDED(ID3D11Device_CreateShaderResourceView(r->dev,
                         (ID3D11Resource *)t->tex, NULL, &t->srv));
}

static void text_set_font(struct text *t, const wchar_t *name, int height)
{
    HFONT font = CreateFontW(-height, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                             DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0,
                             name);
    SelectObject(t->dc, font);
    if (t->font)
        DeleteObject(t->font);
    t->font = font;
    t->str[0] = 0;
}

// The first line gets its own color.
static void text_update(struct render *r, struct text *t, const wchar_t *str,
                        COLORREF first)
{
    if (!wcscmp(t->str, str))
        return;
    wcsncpy(t->str, str, ARRAYSIZE(t->str) - 1);
    str = t->str;

    int pad = 4 * r->dpi / 96;
    size_t line = wcscspn(str, L"\n");
    const wchar_t *rest = str + line + (str[line] == '\n');
    UINT flags = DT_NOPREFIX | DT_NOCLIP;

    RECT a = {0}, b = {0};
    DrawTextW(t->dc, str, (int)line, &a, flags | DT_CALCRECT);
    if (*rest)
        DrawTextW(t->dc, rest, -1, &b, flags | DT_CALCRECT);
    OffsetRect(&a, pad, pad);
    OffsetRect(&b, pad, a.bottom);
    t->w = min(max(a.right, b.right) + pad, t->max_w);
    t->h = min(max(a.bottom, b.bottom) + pad, t->max_h);

    GdiFlush();
    memset(t->bits, 0, (size_t)t->max_w * t->h * 4);
    SetTextColor(t->dc, first);
    DrawTextW(t->dc, str, (int)line, &a, flags);
    SetTextColor(t->dc, RGB(200, 200, 200));
    if (*rest)
        DrawTextW(t->dc, rest, -1, &b, flags);
    GdiFlush();

    D3D11_BOX box = {0, 0, 0, t->w, t->h, 1};
    ID3D11DeviceContext_UpdateSubresource(r->ctx, (ID3D11Resource *)t->tex, 0,
                                          &box, t->bits, t->max_w * 4, 0);
}

static bool create_device(struct render *r, HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC desc = {
        .BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
        .BufferCount = 2,
        .OutputWindow = hwnd,
        .Windowed = TRUE,
        .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD,
    };
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE,
                    NULL, 0, &level, 1, D3D11_SDK_VERSION, &desc, &r->swap,
                    &r->dev, NULL, &r->ctx);
    if (FAILED(hr)) {
        // Software rendering, for example in some remote sessions.
        hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP,
                    NULL, 0, &level, 1, D3D11_SDK_VERSION, &desc, &r->swap,
                    &r->dev, NULL, &r->ctx);
    }
    if (FAILED(hr))
        return false;

    // Less latency: don't queue up frames.
    IDXGIDevice1 *dxgi = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(r->dev, &IID_IDXGIDevice1,
                                              (void **)&dxgi))) {
        IDXGIDevice1_SetMaximumFrameLatency(dxgi, 1);
        IDXGIDevice1_Release(dxgi);
    }
    // Disable the built-in Alt+Enter.
    IDXGIFactory *factory = NULL;
    if (SUCCEEDED(IDXGISwapChain_GetParent(r->swap, &IID_IDXGIFactory,
                                           (void **)&factory))) {
        IDXGIFactory_MakeWindowAssociation(factory, hwnd, DXGI_MWA_NO_ALT_ENTER);
        IDXGIFactory_Release(factory);
    }
    return true;
}

static bool create_histogram(struct render *r)
{
    D3D11_TEXTURE2D_DESC desc = {
        .Width = HIST_BINS,
        .Height = 1,
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
        .SampleDesc.Count = 1,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
    };
    return SUCCEEDED(ID3D11Device_CreateTexture2D(r->dev, &desc, NULL,
                                                  &r->hist_tex)) &&
           SUCCEEDED(ID3D11Device_CreateShaderResourceView(r->dev,
                         (ID3D11Resource *)r->hist_tex, NULL, &r->hist_srv));
}

static bool create_state(struct render *r)
{
    D3D11_SAMPLER_DESC sampler = {
        .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
        .MaxLOD = D3D11_FLOAT32_MAX,
    };
    // Premultiplied alpha.
    D3D11_BLEND_DESC blend = {
        .RenderTarget[0] = {
            .BlendEnable = TRUE,
            .SrcBlend = D3D11_BLEND_ONE,
            .DestBlend = D3D11_BLEND_INV_SRC_ALPHA,
            .BlendOp = D3D11_BLEND_OP_ADD,
            .SrcBlendAlpha = D3D11_BLEND_ONE,
            .DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA,
            .BlendOpAlpha = D3D11_BLEND_OP_ADD,
            .RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL,
        },
    };
    D3D11_BUFFER_DESC cbuf = {
        .ByteWidth = sizeof(struct constants),
        .Usage = D3D11_USAGE_DYNAMIC,
        .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,
    };

    if (FAILED(ID3D11Device_CreateVertexShader(r->dev, g_vs_quad,
                    sizeof(g_vs_quad), NULL, &r->vs)) ||
        FAILED(ID3D11Device_CreatePixelShader(r->dev, g_ps_image,
                    sizeof(g_ps_image), NULL, &r->ps_image)) ||
        FAILED(ID3D11Device_CreatePixelShader(r->dev, g_ps_text,
                    sizeof(g_ps_text), NULL, &r->ps_text)) ||
        FAILED(ID3D11Device_CreatePixelShader(r->dev, g_ps_solid,
                    sizeof(g_ps_solid), NULL, &r->ps_solid)) ||
        FAILED(ID3D11Device_CreatePixelShader(r->dev, g_ps_histogram,
                    sizeof(g_ps_histogram), NULL, &r->ps_histogram)) ||
        FAILED(ID3D11Device_CreateSamplerState(r->dev, &sampler,
                                               &r->sampler)) ||
        FAILED(ID3D11Device_CreateBlendState(r->dev, &blend, &r->blend)) ||
        FAILED(ID3D11Device_CreateBuffer(r->dev, &cbuf, NULL, &r->cbuf)))
        return false;

    // There is only one pipeline setup, so none of this ever changes.
    ID3D11DeviceContext *ctx = r->ctx;
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx,
                                    D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_VSSetShader(ctx, r->vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, 1, &r->cbuf);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &r->cbuf);
    ID3D11DeviceContext_PSSetSamplers(ctx, 0, 1, &r->sampler);
    ID3D11DeviceContext_OMSetBlendState(ctx, r->blend, NULL, 0xffffffff);
    return true;
}

struct render *render_create(HWND hwnd)
{
    struct render *r = calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    // The process can't do anything without this, so there's no cleanup.
    if (!create_device(r, hwnd) || !create_state(r) ||
        !create_histogram(r) ||
        !text_create(r, &r->label, 2048, 512) ||
        !text_create(r, &r->info, 1536, 1536) ||
        !text_create(r, &r->values, 1024, 512) ||
        !text_create(r, &r->hist_text, 1024, 512))
        return NULL;
    render_set_dpi(r, GetDpiForWindow(hwnd));
    RECT rc;
    GetClientRect(hwnd, &rc);
    render_resize(r, rc.right, rc.bottom);
    return r;
}

ID3D11Device *render_device(struct render *r)
{
    return r->dev;
}

void render_set_dpi(struct render *r, int dpi)
{
    r->dpi = dpi;
    text_set_font(&r->label, L"Segoe UI", 13 * dpi / 96);
    text_set_font(&r->info, L"Consolas", 12 * dpi / 96);
    text_set_font(&r->values, L"Consolas", 13 * dpi / 96);
    text_set_font(&r->hist_text, L"Consolas", 12 * dpi / 96);
}

void render_resize(struct render *r, int w, int h)
{
    // Happens when minimized.
    if (w < 1 || h < 1 || (r->target && w == r->w && h == r->h))
        return;
    r->w = w;
    r->h = h;

    SAFE_RELEASE(ID3D11RenderTargetView, r->target);
    ID3D11DeviceContext_OMSetRenderTargets(r->ctx, 0, NULL, NULL);
    IDXGISwapChain_ResizeBuffers(r->swap, 0, w, h, DXGI_FORMAT_UNKNOWN, 0);

    ID3D11Texture2D *buf = NULL;
    if (SUCCEEDED(IDXGISwapChain_GetBuffer(r->swap, 0, &IID_ID3D11Texture2D,
                                           (void **)&buf))) {
        ID3D11Device_CreateRenderTargetView(r->dev, (ID3D11Resource *)buf,
                                            NULL, &r->target);
        ID3D11Texture2D_Release(buf);
    }
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    ID3D11DeviceContext_RSSetViewports(r->ctx, 1, &vp);
}

static D3D11_TEXTURE2D_DESC image_desc(const struct image *img)
{
    return (D3D11_TEXTURE2D_DESC){
        .Width = img->w,
        .Height = img->h,
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = formats[img->depth],
        .SampleDesc.Count = 1,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
    };
}

ID3D11Texture2D *render_upload(ID3D11Device *dev, const struct image *img)
{
    D3D11_TEXTURE2D_DESC desc = image_desc(img);
    UINT stride = img->w * (UINT)image_pixel_size(img);
    if ((size_t)stride * img->h > UPLOAD_MAX)
        return NULL;

    desc.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA data = {img->pixels, stride, 0};
    ID3D11Texture2D *tex = NULL;
    ID3D11Device_CreateTexture2D(dev, &desc, &data, &tex);
    return tex;
}

bool render_set_image(struct render *r, const struct image *img,
                      ID3D11Texture2D *tex)
{
    D3D11_TEXTURE2D_DESC desc = image_desc(img), old = {0};
    desc.MipLevels = 0;
    desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    if (r->tex)
        ID3D11Texture2D_GetDesc(r->tex, &old);
    if (old.Width != desc.Width || old.Height != desc.Height ||
        old.Format != desc.Format)
    {
        SAFE_RELEASE(ID3D11ShaderResourceView, r->srv);
        SAFE_RELEASE(ID3D11Texture2D, r->tex);
        if (FAILED(ID3D11Device_CreateTexture2D(r->dev, &desc, NULL, &r->tex)))
            return false;
        if (FAILED(ID3D11Device_CreateShaderResourceView(r->dev,
                        (ID3D11Resource *)r->tex, NULL, &r->srv))) {
            SAFE_RELEASE(ID3D11Texture2D, r->tex);
            return false;
        }
    }

    ID3D11Resource *dst = (ID3D11Resource *)r->tex;
    if (tex) {
        ID3D11DeviceContext_CopySubresourceRegion(r->ctx, dst, 0, 0, 0, 0,
                                            (ID3D11Resource *)tex, 0, NULL);
    } else {
        ID3D11DeviceContext_UpdateSubresource(r->ctx, dst, 0, NULL,
                    img->pixels, img->w * (UINT)image_pixel_size(img), 0);
    }
    ID3D11DeviceContext_GenerateMips(r->ctx, r->srv);
    r->img_w = img->w;
    r->img_h = img->h;
    r->is_linear = image_is_float(img);
    return true;
}

void render_set_histogram(struct render *r, const struct histogram *hist)
{
    float heights[HIST_BINS][4];
    histogram_heights(hist, heights);
    ID3D11DeviceContext_UpdateSubresource(r->ctx,
            (ID3D11Resource *)r->hist_tex, 0, NULL, heights, 0, 0);
}

static void draw_quad(struct render *r, ID3D11PixelShader *ps,
                      ID3D11ShaderResourceView *srv, double x, double y,
                      double w, double h, struct constants c)
{
    c.dst[0] = (float)(x / r->w * 2 - 1);
    c.dst[1] = (float)(1 - y / r->h * 2);
    c.dst[2] = (float)((x + w) / r->w * 2 - 1);
    c.dst[3] = (float)(1 - (y + h) / r->h * 2);

    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Resource *cbuf = (ID3D11Resource *)r->cbuf;
    if (FAILED(ID3D11DeviceContext_Map(r->ctx, cbuf, 0,
                                       D3D11_MAP_WRITE_DISCARD, 0, &map)))
        return;
    memcpy(map.pData, &c, sizeof(c));
    ID3D11DeviceContext_Unmap(r->ctx, cbuf, 0);

    ID3D11DeviceContext_PSSetShader(r->ctx, ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(r->ctx, 0, 1, &srv);
    ID3D11DeviceContext_Draw(r->ctx, 4, 0);
}

// box is the opacity of the black background.
static void draw_text(struct render *r, struct text *t, int x, int y, float box)
{
    struct constants c = {
        .src = {0, 0, (float)t->w, (float)t->h},
        .color = {0, 0, 0, box},
    };
    draw_quad(r, r->ps_text, t->srv, x, y, t->w, t->h, c);
}

static void draw_solid(struct render *r, const struct shape *s)
{
    // Premultiplied alpha.
    float g = s->gray * s->alpha;
    struct constants c = {.color = {g, g, g, s->alpha}};
    draw_quad(r, r->ps_solid, NULL, s->rect.left, s->rect.top,
              s->rect.right - s->rect.left, s->rect.bottom - s->rect.top, c);
}

static void draw_histogram(struct render *r, const struct frame *f)
{
    struct text *t = &r->hist_text;
    text_update(r, t, f->hist_text, RGB(255, 255, 255));

    struct rect bars = histogram_rect(r->dpi, r->h);
    struct constants c = {
        .src = {0, 0, HIST_BINS, 1},
        .channel = f->channel,
    };
    draw_text(r, t, bars.left, bars.top - t->h, 0.8f);
    draw_quad(r, r->ps_histogram, r->hist_srv, bars.left, bars.top,
              bars.right - bars.left, bars.bottom - bars.top, c);
}

static void draw_magnifier(struct render *r, const struct frame *f)
{
    struct text *t = &r->values;
    text_update(r, t, f->values, RGB(255, 255, 255));

    struct magnifier m;
    magnifier_layout(&m, r->dpi, r->w, r->h, f->cx, f->cy, t->w, t->h);
    draw_solid(r, &m.back[0]);
    draw_solid(r, &m.back[1]);
    draw_text(r, t, m.text.left, m.text.top, 0);

    int half = MAG_PIXELS / 2;
    struct constants c = {
        .src = {(float)(f->px - half), (float)(f->py - half),
                (float)(f->px + half + 1), (float)(f->py + half + 1)},
        .channel = f->channel,
        .is_linear = r->is_linear,
        .nearest = 1,
    };
    draw_quad(r, r->ps_image, r->srv, m.pixels.left, m.pixels.top,
              m.pixels.right - m.pixels.left, m.pixels.bottom - m.pixels.top,
              c);

    for (int n = 0; n < (int)ARRAYSIZE(m.front); n++)
        draw_solid(r, &m.front[n]);
}

void render_draw(struct render *r, const struct frame *f)
{
    static const float black[4] = {0, 0, 0, 1};
    if (!r->target)
        return;

    // Presenting unbinds the target.
    ID3D11DeviceContext_OMSetRenderTargets(r->ctx, 1, &r->target, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(r->ctx, r->target, black);

    if (f->show_image && r->srv) {
        struct constants c = {
            .src = {0, 0, (float)r->img_w, (float)r->img_h},
            .channel = f->channel,
            .is_linear = r->is_linear,
            .nearest = f->zoom >= 1,
        };
        draw_quad(r, r->ps_image, r->srv, f->x, f->y, r->img_w * f->zoom,
                  r->img_h * f->zoom, c);
    }
    if (f->label[0]) {
        text_update(r, &r->label, f->label, RGB(90, 230, 90));
        draw_text(r, &r->label, 0, 0, 0.8f);
    }
    if (f->info[0]) {
        text_update(r, &r->info, f->info, RGB(200, 200, 200));
        draw_text(r, &r->info, max(r->w - r->info.w, 0), 0, 0.8f);
    }
    if (f->histogram)
        draw_histogram(r, f);
    if (f->magnifier && f->show_image && r->srv)
        draw_magnifier(r, f);
}

bool render_present(struct render *r)
{
    // Not waiting for vsync keeps the delay after input as short as possible.
    // This doesn't cause tearing, and frames are only drawn on input anyway.
    HRESULT hr = IDXGISwapChain_Present(r->swap, 0, 0);
    return hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET;
}
