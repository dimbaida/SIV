// Draws into textures and checks the pixels.
//
//   test_render mac/src/shader.metal
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "panel.h"
#include "render.h"
#include "text.h"

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_render.m:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static SivRender *render;

struct pixel {
    uint8_t b, g, r, a;
};

// What was drawn.
struct picture {
    int w, h;
    struct pixel *pixels;
};

static id<MTLTexture> make_target(int w, int h)
{
    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:w
                                    height:h
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget;
    desc.storageMode = MTLStorageModeShared;
    return [device newTextureWithDescriptor:desc];
}

static struct picture finish(id<MTLTexture> target,
                             id<MTLCommandBuffer> commands)
{
    [commands waitUntilCompleted];
    CHECK(commands.status == MTLCommandBufferStatusCompleted);

    struct picture pic = {(int)target.width, (int)target.height, NULL};
    pic.pixels = calloc((size_t)pic.w * pic.h, sizeof(*pic.pixels));
    if (!pic.pixels)
        abort();
    [target getBytes:pic.pixels
         bytesPerRow:pic.w * sizeof(*pic.pixels)
          fromRegion:MTLRegionMake2D(0, 0, pic.w, pic.h)
         mipmapLevel:0];
    return pic;
}

static struct frame frame_at(bool show_image, int x, int y, double zoom,
                             int channel)
{
    return (struct frame){
        .show_image = show_image,
        .x = x,
        .y = y,
        .zoom = zoom,
        .channel = channel,
    };
}

static struct picture draw(struct frame f, NSString *label, int w, int h)
{
    id<MTLTexture> target = make_target(w, h);
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    f.label = label;
    [render draw:&f to:target in:commands];
    [commands commit];
    return finish(target, commands);
}

static struct pixel at(struct picture pic, int x, int y)
{
    return pic.pixels[y * pic.w + x];
}

static bool is_rgb(struct pixel p, int r, int g, int b, int tolerance)
{
    return abs(p.r - r) <= tolerance && abs(p.g - g) <= tolerance &&
           abs(p.b - b) <= tolerance && p.a == 255;
}

static bool is_gray(struct pixel p, int gray, int tolerance)
{
    return is_rgb(p, gray, gray, gray, tolerance);
}

// Shows an image with these pixels.
static void show(int w, int h, enum image_depth depth, const void *pixels)
{
    struct image *img = image_alloc(w, h, depth);
    if (!img)
        abort();
    memcpy(img->pixels, pixels, (size_t)w * h * image_pixel_size(img));
    id<MTLTexture> tex = [render upload:img];
    CHECK(tex);
    [render setImage:tex linear:image_is_float(img)];
    image_free(img);
}

// All values are different, and alpha would be visible if it was used.
static const uint8_t small[2][3][4] = {
    {{255, 0, 10, 255}, {1, 254, 20, 0}, {2, 3, 253, 128}},
    {{100, 110, 120, 1}, {130, 140, 150, 254}, {160, 170, 180, 64}},
};

// The small image is at x/y with whole pixels of this size, and black is
// around it.
static bool is_small(struct picture pic, int x, int y, int size, int channel)
{
    for (int py = 0; py < pic.h; py++) {
        for (int px = 0; px < pic.w; px++) {
            struct pixel p = at(pic, px, py);
            bool inside = px >= x && py >= y && px < x + 3 * size &&
                          py < y + 2 * size;
            const uint8_t *c = inside ? small[(py - y) / size][(px - x) / size]
                                      : (const uint8_t[4]){0};
            if (channel ? !is_gray(p, c[channel - 1], 0)
                        : !is_rgb(p, c[0], c[1], c[2], 0)) {
                fprintf(stderr, "at %d/%d: %d %d %d %d\n", px, py, p.r, p.g,
                        p.b, p.a);
                return false;
            }
        }
    }
    return true;
}

static void test_position(void)
{
    static const struct {
        int x, y, zoom, channel;
    } cases[] = {
        {10, 20, 1, 0},   {10, 20, 4, 0}, {-1, 0, 1, 0},  {-5, -3, 4, 0},
        {62, 47, 1, 0},   {10, 20, 1, 1}, {10, 20, 1, 2}, {10, 20, 4, 3},
        {10, 20, 1, 4},   {0, 0, 7, 0},   {-100, 0, 4, 0},
    };
    show(3, 2, DEPTH_U8, small);
    for (size_t n = 0; n < sizeof(cases) / sizeof(*cases); n++) {
        struct frame f = frame_at(true, cases[n].x, cases[n].y, cases[n].zoom,
                                  cases[n].channel);
        struct picture pic = draw(f, @"", 64, 48);
        if (!CHECK(is_small(pic, f.x, f.y, cases[n].zoom, f.channel)))
            fprintf(stderr, "case %zu\n", n);
        free(pic.pixels);
    }

    // Nothing but black.
    struct picture pic = draw(frame_at(false, 0, 0, 1, 0), @"", 64, 48);
    CHECK(is_small(pic, 100, 100, 1, 0));
    free(pic.pixels);
    [render setImage:nil linear:false];
    pic = draw(frame_at(true, 0, 0, 1, 0), @"", 64, 48);
    CHECK(is_small(pic, 100, 100, 1, 0));
    free(pic.pixels);
}

// Pinching on a trackpad leads to any zoom.
static void test_uneven_zoom(void)
{
    static const double zooms[] = {1.01, 1.37, 2.5, 3.3, 17.77};
    show(3, 2, DEPTH_U8, small);
    for (size_t n = 0; n < sizeof(zooms) / sizeof(*zooms); n++) {
        double zoom = zooms[n];
        struct picture pic = draw(frame_at(true, 0, 0, zoom, 0), @"", 64, 48);
        bool ok = true;
        for (int y = 0; y < 48 && (y + 0.5) / zoom < 2; y++) {
            for (int x = 0; x < 64 && (x + 0.5) / zoom < 3; x++) {
                const uint8_t *c = small[(int)((y + 0.5) / zoom)]
                                        [(int)((x + 0.5) / zoom)];
                ok &= is_rgb(at(pic, x, y), c[0], c[1], c[2], 0);
            }
        }
        if (!CHECK(ok))
            fprintf(stderr, "zoom %g\n", zoom);
        free(pic.pixels);
    }
}

// Far from the start of a large image, where positions are the least exact.
static void test_far_away(void)
{
    enum { W = IMAGE_MAX_SIZE };
    uint8_t (*pixels)[4] = malloc(W * 4);
    if (!pixels)
        abort();
    for (int x = 0; x < W; x++) {
        pixels[x][0] = x & 255;
        pixels[x][1] = x >> 8;
        pixels[x][2] = 77;
        pixels[x][3] = 255;
    }
    show(W, 1, DEPTH_U8, pixels);
    free(pixels);
    for (int zoom = 1; zoom <= 64; zoom *= 4) {
        int first = W - 64 / zoom;
        struct picture pic = draw(frame_at(true, -first * zoom, 0, zoom, 0),
                                  @"", 64, 1);
        bool ok = true;
        for (int x = 0; x < 64; x++) {
            int n = first + x / zoom;
            ok &= is_rgb(at(pic, x, 0), n & 255, n >> 8, 77, 0);
        }
        if (!CHECK(ok))
            fprintf(stderr, "zoom %d\n", zoom);
        free(pic.pixels);
    }
}

static void test_mipmaps(void)
{
    uint8_t integer[8][8][4];
    uint16_t deep[8][8][4];
    float linear[8][8][4];
    for (int n = 0; n < 8 * 8; n++) {
        int white = (n + n / 8) & 1;
        for (int c = 0; c < 4; c++) {
            integer[n / 8][n % 8][c] = white * 255;
            deep[n / 8][n % 8][c] = white * 65535;
            linear[n / 8][n % 8][c] = white;
        }
    }
    struct {
        enum image_depth depth;
        const void *pixels;
        int gray, tolerance;
    } cases[] = {
        {DEPTH_U8, integer, 127, 1},
        {DEPTH_U16, deep, 127, 1},
        // The curve comes after the average.
        {DEPTH_F32, linear, 188, 1},
    };
    for (int n = 0; n < 3; n++) {
        show(8, 8, cases[n].depth, cases[n].pixels);
        struct picture pic = draw(frame_at(true, 2, 3, 0.5, 0), @"", 64, 48);
        bool ok = true;
        for (int y = 0; y < 48; y++) {
            for (int x = 0; x < 64; x++) {
                bool inside = x >= 2 && x < 6 && y >= 3 && y < 7;
                ok &= is_gray(at(pic, x, y), inside ? cases[n].gray : 0,
                              inside ? cases[n].tolerance : 0);
            }
        }
        if (!CHECK(ok))
            fprintf(stderr, "case %d\n", n);
        free(pic.pixels);
    }
}

static void test_depths(void)
{
    static const uint16_t deep[4][4] = {
        {0, 257, 65535, 0}, {1000, 30000, 50000, 65535},
        {128, 129, 32768, 1}, {64250, 12345, 54321, 40000},
    };
    show(4, 1, DEPTH_U16, deep);
    for (int channel = 0; channel <= 4; channel++) {
        struct picture pic = draw(frame_at(true, 0, 0, 1, channel), @"", 64,
                                  48);
        for (int x = 0; x < 4; x++) {
            int v[4];
            for (int c = 0; c < 4; c++)
                v[c] = (int)lround(deep[x][c] / 257.0);
            struct pixel p = at(pic, x, 0);
            CHECK(channel ? is_gray(p, v[channel - 1], 1)
                          : is_rgb(p, v[0], v[1], v[2], 1));
        }
        free(pic.pixels);
    }

    // The last ones are in the dark, straight part of the curve.
    static const float f32[3][4] = {
        {0.5f, -1, 2, 0.5f}, {NAN, INFINITY, -INFINITY, NAN},
        {0.002f, 0.18f, 1, 2},
    };
    static const uint16_t f16[3][4] = {
        {0x3800, 0xbc00, 0x4000, 0x3800}, {0x7e00, 0x7c00, 0xfc00, 0x7e00},
        {0x1819, 0x31c3, 0x3c00, 0x4000},
    };
    static const int want[3][4] = {
        {188, 0, 255, 128}, {0, 255, 0, 0}, {7, 118, 255, 255},
    };
    for (int half = 0; half < 2; half++) {
        if (half)
            show(3, 1, DEPTH_F16, f16);
        else
            show(3, 1, DEPTH_F32, f32);
        for (int channel = 0; channel <= 4; channel++) {
            struct picture pic = draw(frame_at(true, 0, 0, 1, channel),
                                      @"", 64, 48);
            for (int x = 0; x < 3; x++) {
                const int *v = want[x];
                struct pixel p = at(pic, x, 0);
                if (!CHECK(channel ? is_gray(p, v[channel - 1], 1)
                                   : is_rgb(p, v[0], v[1], v[2], 1)))
                    fprintf(stderr, "half %d, channel %d, x %d: %d %d %d\n",
                            half, channel, x, p.r, p.g, p.b);
            }
            free(pic.pixels);
        }
    }
}

// From a plain thread, like in the loader. The main thread waits for it here.
static void test_upload(void)
{
    static const struct {
        int w, h;
        enum image_depth depth;
    } cases[] = {
        {1, 1, DEPTH_U8}, {1, 5, DEPTH_U16}, {IMAGE_MAX_SIZE, 2, DEPTH_F16},
        {IMAGE_MAX_SIZE, 2, DEPTH_F32}, {3, IMAGE_MAX_SIZE, DEPTH_F32},
    };
    for (size_t n = 0; n < sizeof(cases) / sizeof(*cases); n++) {
        struct image *img = image_alloc(cases[n].w, cases[n].h,
                                        cases[n].depth);
        if (!img)
            abort();
        // White, because black is also what is drawn without an image.
        for (size_t v = (size_t)img->w * img->h * 4; v-- > 0;) {
            switch (img->depth) {
            case DEPTH_U8:
                ((uint8_t *)img->pixels)[v] = 255;
                break;
            case DEPTH_U16:
                ((uint16_t *)img->pixels)[v] = 65535;
                break;
            case DEPTH_F16:
                ((uint16_t *)img->pixels)[v] = 0x3c00;
                break;
            case DEPTH_F32:
                ((float *)img->pixels)[v] = 1;
                break;
            }
        }
        __block id<MTLTexture> tex;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [NSThread detachNewThreadWithBlock:^{
            tex = [render upload:img];
            dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        if (CHECK(tex)) {
            CHECK((int)tex.width == img->w && (int)tex.height == img->h);
            CHECK((1 << tex.mipmapLevelCount) > MAX(img->w, img->h));
            [render setImage:tex linear:image_is_float(img)];
            for (double zoom = 0.01; zoom < 200; zoom *= 10) {
                struct picture pic = draw(frame_at(true, 0, 0, zoom, 0),
                                          @"", 64, 48);
                // A smaller image doesn't reach the middle of the pixel.
                bool visible = MIN(img->w, img->h) * zoom > 0.5;
                CHECK(is_gray(at(pic, 0, 0), visible ? 255 : 0, 0));
                free(pic.pixels);
            }
        }
        image_free(img);
    }
}

struct label {
    int w, h;
    int green, gray; // pixels in the color of the text
    int full_green, full_gray; // the same without any black in it
    int green_end, gray_start; // rows
};

// The box is visible over the white image, and the text has its own colors
// over black.
static struct label draw_label(NSString *text, double scale, int w, int h)
{
    struct label l = {.gray_start = h};
    [render setScale:scale];
    struct picture pic = draw(frame_at(true, 0, 0, 10000, 0), text, w, h);
    while (l.w < w && !is_gray(at(pic, l.w, 0), 255, 0))
        l.w++;
    while (l.h < h && !is_gray(at(pic, 0, l.h), 255, 0))
        l.h++;
    free(pic.pixels);

    pic = draw(frame_at(false, 0, 0, 1, 0), text, w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            struct pixel p = at(pic, x, y);
            // Thin lines don't cover any pixel completely at scale 1.
            int edge = (int)lround(p.g * 90 / 230.0);
            if (p.g > 115 && is_rgb(p, edge, p.g, edge, 1)) {
                l.green++;
                l.green_end = y + 1;
            }
            if (p.g > 100 && is_gray(p, p.g, 0)) {
                l.gray++;
                l.gray_start = MIN(l.gray_start, y);
            }
            l.full_green += is_rgb(p, 90, 230, 90, 0);
            l.full_gray += is_gray(p, 200, 0);
            if (x >= l.w || y >= l.h)
                CHECK(is_gray(p, 0, 0));
        }
    }
    free(pic.pixels);
    return l;
}

static void show_white(void)
{
    show(1, 1, DEPTH_U8, (const uint8_t[4]){255, 255, 255, 255});
}

static void test_label(void)
{
    show_white();
    struct label one = draw_label(@"Їжак\nb", 1, 200, 150);
    struct label two = draw_label(@"Їжак\nb", 2, 200, 150);
    CHECK(one.green && one.gray && two.full_green && two.full_gray);
    CHECK(one.green_end <= one.gray_start && two.green_end <= two.gray_start);
    CHECK(one.w > 20 && one.w < 60 && one.h > 30 && one.h < 50);
    CHECK(abs(two.w - one.w * 2) <= 2 && abs(two.h - one.h * 2) <= 2);
    // Again with the first scale, and with the letters taken apart.
    struct label again = draw_label(@"Їжак\nb", 1, 200, 150);
    CHECK(!memcmp(&again, &one, sizeof(one)));
    again = draw_label(@"Їжак\nb".decomposedStringWithCanonicalMapping, 1, 200,
                       150);
    CHECK(again.w == one.w && again.h == one.h);
    // One line has no gray, and an empty first one is still there.
    struct label line = draw_label(@"b", 1, 200, 150);
    CHECK(line.green && !line.gray && line.h < one.h);
    line = draw_label(@"\nb", 1, 200, 150);
    CHECK(!line.green && line.gray && line.h == one.h);
    CHECK(draw_label(@"a\nb\nc", 1, 200, 150).h > one.h);

    // The box lets 20% through. Text is only as wide as needed, and gray at
    // its edges, not colored.
    [render setScale:1];
    struct picture pic = draw(frame_at(true, 0, 0, 10000, 0), @"\nb", 200,
                              150);
    CHECK(is_gray(at(pic, 0, 0), 51, 1));
    bool gray = true;
    for (int n = 0; n < pic.w * pic.h; n++)
        gray &= is_gray(pic.pixels[n], pic.pixels[n].g, 0);
    CHECK(gray);
    free(pic.pixels);

    // Nothing at all.
    struct label none = draw_label(@"", 1, 200, 150);
    CHECK(none.w == 0 && none.h == 0);
}

static void test_unusual_labels(void)
{
    show_white();
    NSString *lone = [NSString stringWithCharacters:(const unichar[]){0xd83d}
                                             length:1];
    NSArray<NSString *> *texts = @[
        @"👩‍👩‍👧‍👦🇺🇦.png\n👍🏽", @"صورة.png\nعربي", @"画像.png\n한국어",
        @"ภาพ.png\nहिन्दी", @"a\tb\r\nc\x01", @"\n", @"\n\n\n", lone,
    ];
    for (NSString *text in texts) {
        struct label l = draw_label(text, 2, 600, 200);
        if (!CHECK(l.w > 0 && l.w < 600 && l.h > 0 && l.h < 200))
            NSLog(@"%@", text);
    }

    // Much more than fits, also in ways that can't be split.
    NSString *zeros = [@"" stringByPaddingToLength:100000
                                        withString:@"0"
                                   startingAtIndex:0];
    texts = @[
        zeros, [@"a\n" stringByAppendingString:zeros],
        [zeros stringByReplacingOccurrencesOfString:@"0" withString:@"👍🏽"],
        [@"a" stringByAppendingString:
            [zeros stringByReplacingOccurrencesOfString:@"0"
                                             withString:@"\u0301"]],
    ];
    for (NSString *text in texts) {
        struct label l = draw_label(text, 2, 600, 200);
        CHECK(l.w > 0 && l.h > 0 && l.h < 200);
    }
    CHECK(draw_label(zeros, 2, 600, 200).w == 600);
    NSString *lines = [zeros stringByReplacingOccurrencesOfString:@"0"
                                                       withString:@"b\n"];
    struct label l = draw_label(lines, 2, 600, 200);
    CHECK(l.h == 200 && l.w < 600 && l.gray);
}

// The text of a frame that the GPU hasn't drawn yet stays the same.
static void test_label_in_flight(void)
{
    show_white();
    [render setScale:1];
    struct frame f = frame_at(true, 0, 0, 10000, 0);
    id<MTLTexture> targets[2];
    id<MTLCommandBuffer> commands[2];
    NSString *texts[] = {@"MMMM", @"i"};
    for (int n = 0; n < 2; n++) {
        targets[n] = make_target(200, 150);
        commands[n] = [queue commandBuffer];
        f.label = texts[n];
        [render draw:&f to:targets[n] in:commands[n]];
    }
    for (int n = 0; n < 2; n++)
        [commands[n] commit];
    for (int n = 0; n < 2; n++) {
        struct picture late = finish(targets[n], commands[n]);
        struct picture want = draw(f, texts[n], 200, 150);
        CHECK(!memcmp(late.pixels, want.pixels, 200 * 150 * 4));
        free(late.pixels);
        free(want.pixels);
    }
}

// The panels are tested in a window of this size.
#define WIN_W 1000
#define WIN_H 800

// As long as the real text.
#define VALUES @"X 10  Y 9            \nR     1  0.00392157  \n" \
                "G     2  0.00784314  \nB     3  0.0117647   \n" \
                "A     4  0.0156863   "

// More than MAG_PIXELS, so that the magnifier can be full.
#define SIDE 20

// Every pixel has its own color.
static void show_colors(uint8_t (*pixels)[4])
{
    for (int n = 0; n < SIDE * SIDE; n++) {
        pixels[n][0] = n % SIDE * 12;
        pixels[n][1] = n / SIDE * 12;
        pixels[n][2] = 255 - n % 251;
        pixels[n][3] = n % 241;
    }
    show(SIDE, SIDE, DEPTH_U8, pixels);
}

// Also with values that can't be displayed.
static void show_floats(void)
{
    static float pixels[SIDE * SIDE][4];
    for (int n = 0; n < SIDE * SIDE; n++) {
        for (int c = 0; c < 4; c++)
            pixels[n][c] = (n * (c + 3) % 401) / 300.0f - 0.1f;
    }
    pixels[9 * SIDE + 9][0] = NAN;
    pixels[9 * SIDE + 9][1] = INFINITY;
    pixels[9 * SIDE + 11][2] = -INFINITY;
    show(SIDE, SIDE, DEPTH_F32, pixels);
}

// The image itself is outside of the window.
static struct frame magnifier_at(int px, int py, int cx, int cy, int channel)
{
    struct frame f = frame_at(true, -5000, 0, 1, channel);
    f.values = VALUES;
    f.px = px;
    f.py = py;
    f.cx = cx;
    f.cy = cy;
    return f;
}

static bool same(struct pixel a, struct pixel b)
{
    return !memcmp(&a, &b, sizeof(a));
}

// The layout for the size of the text, which is what's left of the border in
// a picture with nothing else in the window.
static bool find_magnifier(struct picture pic, struct frame f, int scale,
                           struct magnifier *m, int *text_w, int *text_h)
{
    struct rect r = {pic.w, pic.h, 0, 0};
    for (int y = 0; y < pic.h; y++) {
        for (int x = 0; x < pic.w; x++) {
            // Not the cursor.
            if ((x <= f.cx + 11 * scale && y <= f.cy + 11 * scale) ||
                is_gray(at(pic, x, y), 0, 0))
                continue;
            r.left = MIN(r.left, x);
            r.top = MIN(r.top, y);
            r.right = MAX(r.right, x + 1);
            r.bottom = MAX(r.bottom, y + 1);
        }
    }
    int dpi = 96 * scale;
    magnifier_layout(m, dpi, pic.w, pic.h, f.cx, f.cy, 0, 0);
    int border = m->back[1].rect.left - m->back[0].rect.left;
    *text_w = r.right - r.left - border * 2;
    *text_h = r.bottom - r.top - border * 2 -
              (m->pixels.bottom - m->pixels.top);
    if (!CHECK(*text_w > 0 && *text_h > 0))
        return false;
    magnifier_layout(m, dpi, pic.w, pic.h, f.cx, f.cy, *text_w, *text_h);
    return CHECK(!memcmp(&m->back[0].rect, &r, sizeof(r)));
}

// The color in the middle of a magnified pixel.
static struct pixel cell_at(struct picture pic, const struct magnifier *m,
                            int x, int y)
{
    int cell = (m->pixels.right - m->pixels.left) / MAG_PIXELS;
    return at(pic, m->pixels.left + x * cell + cell / 2,
              m->pixels.top + y * cell + cell / 2);
}

// The brightest value of the first line of text in r, and of all others.
static void line_brightness(struct picture pic, struct rect r, int *first,
                            int *rest)
{
    *first = *rest = 0;
    int lines = 0;
    bool before = false;
    for (int y = r.top; y < r.bottom; y++) {
        int row = 0;
        for (int x = r.left; x < r.right; x++)
            row = MAX(row, at(pic, x, y).g);
        // More than what is behind the values.
        bool text = row > 40;
        lines += text && !before;
        before = text;
        if (text && lines == 1)
            *first = MAX(*first, row);
        else if (text)
            *rest = MAX(*rest, row);
    }
}

static void test_magnifier(void)
{
    uint8_t colors[SIDE * SIDE][4];
    int px = 10, py = 9, half = MAG_PIXELS / 2;
    for (int n = 0; n < 2 * 2 * 5; n++) {
        bool floats = n % 2;
        int scale = n / 2 % 2 + 1, channel = n / 4;
        if (floats)
            show_floats();
        else
            show_colors(colors);
        [render setScale:scale];
        struct frame f = magnifier_at(px, py, WIN_W / 2, WIN_H / 2, channel);
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct picture image = draw(frame_at(true, 0, 0, 1, channel), nil,
                                    SIDE, SIDE);
        struct magnifier m;
        int text_w, text_h;
        bool ok = find_magnifier(pic, f, scale, &m, &text_w, &text_h);
        for (int y = 0; ok && y < MAG_PIXELS; y++) {
            for (int x = 0; x < MAG_PIXELS; x++) {
                int ix = px - half + x, iy = py - half + y;
                struct pixel p = cell_at(pic, &m, x, y);
                ok &= same(p, at(image, ix, iy));
                const uint8_t *c = colors[iy * SIDE + ix];
                if (!floats)
                    ok &= channel ? is_gray(p, c[channel - 1], 0)
                                  : is_rgb(p, c[0], c[1], c[2], 0);
            }
        }
        if (!CHECK(ok))
            fprintf(stderr, "floats %d, scale %d, channel %d\n", floats, scale,
                    channel);

        // Thin lines don't cover any pixel completely at scale 1.
        if (ok && scale == 2) {
            int first, rest;
            line_brightness(pic, m.text, &first, &rest);
            // 200, and what is visible of the gray background through it.
            CHECK(first == 255 && rest == 207);
        }
        // The cursor covers the pixel that it is at.
        CHECK(is_gray(at(pic, f.cx, f.cy), 255, 0));
        free(pic.pixels);
        free(image.pixels);
    }
}

static void test_magnifier_outside(void)
{
    uint8_t colors[SIDE * SIDE][4];
    show_colors(colors);
    static const int positions[][2] = {
        {0, 0}, {SIDE - 1, SIDE - 1}, {-100, 5}, {5, SIDE + 100},
    };
    [render setScale:2];
    for (int n = 0; n < 4; n++) {
        struct frame f = magnifier_at(positions[n][0], positions[n][1],
                                      WIN_W / 2, WIN_H / 2, 0);
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct magnifier m;
        int text_w, text_h;
        bool ok = find_magnifier(pic, f, 2, &m, &text_w, &text_h);
        for (int y = 0; ok && y < MAG_PIXELS; y++) {
            for (int x = 0; x < MAG_PIXELS; x++) {
                int ix = f.px - MAG_PIXELS / 2 + x;
                int iy = f.py - MAG_PIXELS / 2 + y;
                struct pixel p = cell_at(pic, &m, x, y);
                if (ix < 0 || iy < 0 || ix >= SIDE || iy >= SIDE) {
                    ok &= is_gray(p, 31, 0);
                } else {
                    const uint8_t *c = colors[iy * SIDE + ix];
                    ok &= is_rgb(p, c[0], c[1], c[2], 0);
                }
            }
        }
        if (!CHECK(ok))
            fprintf(stderr, "position %d\n", n);
        free(pic.pixels);
    }
}

// One full bin at each end and in the middle.
static void set_ends(void)
{
    static struct histogram hist;
    for (int c = 0; c < 4; c++)
        hist.bins[c][0] = hist.bins[c][128] = hist.bins[c][255] = 1000;
    [render setHistogram:&hist];
}

// The magnifier is in front of all other panels, and never cut off.
static void test_magnifier_position(void)
{
    static const int corners[][2] = {
        {0, 0}, {WIN_W - 1, 0}, {0, WIN_H - 1}, {WIN_W - 1, WIN_H - 1},
    };
    uint8_t colors[SIDE * SIDE][4];
    show_colors(colors);
    set_ends();
    for (int scale = 1; scale <= 2; scale++) {
        [render setScale:scale];
        struct frame f = magnifier_at(10, 9, WIN_W / 2, WIN_H / 2, 0);
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct magnifier m;
        int text_w, text_h;
        bool found = find_magnifier(pic, f, scale, &m, &text_w, &text_h);
        free(pic.pixels);
        for (int n = 0; found && n < 4; n++) {
            f.cx = corners[n][0];
            f.cy = corners[n][1];
            f.info = f.histogram = @"MMMMMMMMMMMMMMMM\nMMMM\nMMMM\nMMMM";
            magnifier_layout(&m, 96 * scale, WIN_W, WIN_H, f.cx, f.cy, text_w,
                             text_h);
            struct rect r = m.back[0].rect;
            if (!CHECK(r.left >= 0 && r.top >= 0 && r.right <= WIN_W &&
                       r.bottom <= WIN_H))
                continue;
            pic = draw(f, @"MMMMMMMMMMMMMMMM\nMMMM\nMMMM", WIN_W, WIN_H);
            bool ok = is_gray(at(pic, f.cx, f.cy), 255, 0);
            for (int x = r.left; x < r.right; x++) {
                ok &= is_gray(at(pic, x, r.top), 153, 0) &&
                      is_gray(at(pic, x, r.bottom - 1), 153, 0);
            }
            for (int y = r.top; y < r.bottom; y++) {
                ok &= is_gray(at(pic, r.left, y), 153, 0) &&
                      is_gray(at(pic, r.right - 1, y), 153, 0);
            }
            if (!CHECK(ok))
                fprintf(stderr, "scale %d, corner %d\n", scale, n);
            free(pic.pixels);
        }
    }
}

// Lines and cursor over black and white.
static void test_magnifier_lines(void)
{
    static uint8_t pixels[SIDE * SIDE][4];
    for (int white = 0; white < 2; white++) {
        memset(pixels, white * 255, sizeof(pixels));
        show(SIDE, SIDE, DEPTH_U8, pixels);
        [render setScale:2];
        struct frame f = magnifier_at(10, 9, WIN_W / 2, WIN_H / 2, 0);
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct magnifier m;
        int text_w, text_h;
        if (find_magnifier(pic, f, 2, &m, &text_w, &text_h)) {
            // Away from where they cross.
            for (int n = 0; n < 8; n++) {
                const struct shape *line = &m.front[n];
                double v = line->gray * line->alpha +
                           white * (1 - line->alpha);
                CHECK(is_gray(at(pic, line->rect.left, line->rect.top),
                              (int)lround(v * 255), 1));
            }
        }
        free(pic.pixels);

        // The black edge is only visible over something.
        f.x = f.y = 0;
        f.zoom = 100;
        pic = draw(f, nil, WIN_W, WIN_H);
        struct rect cross[CURSOR_RECTS];
        cursor_rects(96 * 2, cross);
        for (int n = 0; n < CURSOR_RECTS; n++) {
            int x = f.cx + cross[n].left, y = f.cy + cross[n].top;
            CHECK(is_gray(at(pic, x, y), 255, 0));
            CHECK(is_gray(at(pic, x - 1, y - 1), 0, 0));
        }
        free(pic.pixels);
    }
}

// Panels without text leave no trace, and there's no magnifier without an
// image.
static void test_hidden(void)
{
    uint8_t colors[SIDE * SIDE][4];
    show_colors(colors);
    set_ends();
    [render setScale:2];
    struct picture want = draw(frame_at(true, 0, 0, 30, 0), nil, WIN_W, WIN_H);
    for (int n = 0; n < 2; n++) {
        struct frame f = magnifier_at(10, 9, WIN_W / 2, WIN_H / 2, 0);
        f.x = 0;
        f.zoom = 30;
        f.values = f.info = f.histogram = n ? @"" : nil;
        struct picture pic = draw(f, f.values, WIN_W, WIN_H);
        CHECK(!memcmp(pic.pixels, want.pixels, (size_t)WIN_W * WIN_H * 4));
        free(pic.pixels);
    }
    free(want.pixels);

    struct frame f = magnifier_at(10, 9, WIN_W / 2, WIN_H / 2, 0);
    f.show_image = false;
    struct picture pic = draw(f, nil, WIN_W, WIN_H);
    CHECK(is_small(pic, WIN_W, WIN_H, 1, 0));
    free(pic.pixels);
}

static void test_histogram(void)
{
    set_ends();
    show_white();
    for (int n = 0; n < 4; n++) {
        int scale = n / 2 + 1;
        bool white = n % 2;
        [render setScale:scale];
        struct frame f = frame_at(white, 0, 0, 10000, 0);
        f.histogram = @"M\nM";
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct rect r = histogram_rect(96 * scale, WIN_H);
        int bin = (r.right - r.left) / HIST_BINS;
        // 20% of the image is visible through all of it.
        int back = white ? 51 : 0;
        bool ok = true;
        for (int y = r.top; y < r.bottom; y++) {
            for (int x = r.left; x < r.right; x++) {
                int b = (x - r.left) / bin;
                bool full = b == 0 || b == 128 || b == 255;
                ok &= is_gray(at(pic, x, y), back + (full ? 204 : 0), 1);
            }
            ok &= is_gray(at(pic, r.right, y), white ? 255 : 0, 0);
        }
        CHECK(ok);

        // The text is directly above, and also in a box.
        if (!white && scale == 2) {
            struct rect above = {r.left, r.top - 80, r.right, r.top};
            int first, rest;
            line_brightness(pic, above, &first, &rest);
            CHECK(first == 255 && rest == 200);
        }
        CHECK(is_gray(at(pic, r.left, r.top - 1), back, 1));
        free(pic.pixels);
    }
}

// Bars start at the bottom and are as high as their part of the highest one.
static void test_histogram_heights(void)
{
    static const struct {
        int bin;
        uint32_t red, green, blue;
    } bins[] = {
        {20, 1000, 1000, 1000}, {21, 500, 500, 500}, {22, 250, 250, 250},
        {23, 0, 0, 0}, {30, 750, 250, 0}, {31, 250, 1000, 500},
    };
    enum { BINS = sizeof(bins) / sizeof(*bins) };
    static struct histogram hist;
    for (int n = 0; n < BINS; n++) {
        hist.bins[0][bins[n].bin] = bins[n].red;
        hist.bins[1][bins[n].bin] = bins[n].green;
        hist.bins[2][bins[n].bin] = bins[n].blue;
    }
    [render setHistogram:&hist];
    show_white();
    for (int scale = 1; scale <= 2; scale++) {
        [render setScale:scale];
        struct frame f = frame_at(true, 0, 0, 10000, 0);
        f.histogram = @"M";
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        struct rect r = histogram_rect(96 * scale, WIN_H);
        int w = (r.right - r.left) / HIST_BINS, h = r.bottom - r.top;
        for (int n = 0; n < BINS; n++) {
            bool ok = true;
            for (int y = 0; y < h; y++) {
                // The white image is visible through the box.
                int above = (h - 1 - y) * 1000 / h;
                int red = above < (int)bins[n].red ? 255 : 51;
                int green = above < (int)bins[n].green ? 255 : 51;
                int blue = above < (int)bins[n].blue ? 255 : 51;
                for (int x = 0; x < w; x++) {
                    ok &= is_rgb(at(pic, r.left + bins[n].bin * w + x,
                                    r.top + y), red, green, blue, 1);
                }
            }
            if (!CHECK(ok))
                fprintf(stderr, "scale %d, bin %d\n", scale, bins[n].bin);
        }
        free(pic.pixels);
    }
}

static void test_histogram_channels(void)
{
    static struct histogram hist;
    hist.bins[0][100] = hist.bins[1][100] = 5;
    [render setHistogram:&hist];
    [render setScale:1];
    static const int want[5][3] = {
        {204, 204, 0}, {204, 204, 204}, {204, 204, 204}, {0, 0, 0}, {0, 0, 0},
    };
    struct rect r = histogram_rect(96, WIN_H);
    for (int channel = 0; channel <= 4; channel++) {
        struct frame f = frame_at(false, 0, 0, 1, channel);
        f.histogram = @"M";
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        const int *v = want[channel];
        CHECK(is_rgb(at(pic, r.left + 100, r.top), v[0], v[1], v[2], 0));
        CHECK(is_rgb(at(pic, r.left + 100, r.bottom - 1), v[0], v[1], v[2],
                     0));
        CHECK(is_gray(at(pic, r.left + 99, r.bottom - 1), 0, 0));
        CHECK(is_gray(at(pic, r.left + 101, r.bottom - 1), 0, 0));
        free(pic.pixels);
    }
}

// The histogram of a frame that the GPU hasn't drawn yet stays the same.
static void test_histogram_in_flight(void)
{
    [render setScale:1];
    struct frame f = frame_at(false, 0, 0, 1, 0);
    f.histogram = @"M";
    id<MTLTexture> targets[2];
    id<MTLCommandBuffer> commands[2];
    for (int n = 0; n < 2; n++) {
        struct histogram hist = {0};
        hist.bins[0][50 + n * 100] = 1;
        [render setHistogram:&hist];
        targets[n] = make_target(WIN_W, WIN_H);
        commands[n] = [queue commandBuffer];
        [render draw:&f to:targets[n] in:commands[n]];
    }
    for (int n = 0; n < 2; n++)
        [commands[n] commit];
    for (int n = 0; n < 2; n++) {
        struct picture pic = finish(targets[n], commands[n]);
        CHECK(is_rgb(at(pic, 50, WIN_H - 1), n ? 0 : 204, 0, 0, 0));
        CHECK(is_rgb(at(pic, 150, WIN_H - 1), n ? 204 : 0, 0, 0, 0));
        free(pic.pixels);
    }
}

static void test_info(void)
{
    // Higher than the window of the other tests, to see every line.
    enum { LINES = 45, H = 1400 };
    NSString *info = [@"" stringByPaddingToLength:LINES * 5 - 1
                                       withString:@"MMMM\n"
                                  startingAtIndex:0];
    show_white();
    [render setScale:2];
    struct frame f = frame_at(true, 0, 0, 10000, 0);
    f.info = info;
    struct picture pic = draw(f, nil, WIN_W, H);
    int left = 0;
    while (left < WIN_W && is_gray(at(pic, left, 0), 255, 0))
        left++;
    CHECK(left > WIN_W / 2 && left < WIN_W - 50);
    CHECK(is_gray(at(pic, WIN_W - 1, 0), 51, 1));
    free(pic.pixels);

    f.show_image = false;
    pic = draw(f, nil, WIN_W, H);
    int lines = 0, full = 0, brightest = 0;
    bool before = false;
    for (int y = 0; y < H; y++) {
        bool text = false;
        for (int x = left; x < WIN_W; x++) {
            struct pixel p = at(pic, x, y);
            text |= p.g > 100;
            full += is_gray(p, 200, 0);
            brightest = MAX(brightest, p.g);
        }
        lines += text && !before;
        before = text;
    }
    CHECK(lines == LINES);
    CHECK(full && brightest == 200);
    free(pic.pixels);

    // The start of the lines stays visible in a small window.
    f.show_image = true;
    pic = draw(f, nil, 40, 40);
    struct picture wide = draw(f, nil, WIN_W, H);
    bool ok = true;
    for (int y = 0; y < 40; y++) {
        for (int x = 0; x < 40; x++)
            ok &= same(at(pic, x, y), at(wide, left + x, y));
    }
    CHECK(ok);
    free(pic.pixels);
    free(wide.pixels);
}

// Otherwise, the columns of the panels wouldn't line up.
static void test_fixed_width(void)
{
    [render setScale:1];
    show_white();
    int info[2] = {0}, histogram[2] = {0}, values[2] = {0};
    for (int n = 0; n < 2; n++) {
        // Wider than the magnified pixels.
        NSString *text = [@"" stringByPaddingToLength:40
                                           withString:n ? @"M" : @"i"
                                      startingAtIndex:0];
        struct frame f = frame_at(true, 0, 0, 10000, 0);
        f.info = f.histogram = text;
        struct picture pic = draw(f, nil, WIN_W, WIN_H);
        int above = histogram_rect(96, WIN_H).top - 1;
        for (int x = 0; x < WIN_W; x++) {
            info[n] += !is_gray(at(pic, x, 0), 255, 0);
            histogram[n] += !is_gray(at(pic, x, above), 255, 0);
        }
        free(pic.pixels);

        f = magnifier_at(0, 0, WIN_W / 2, WIN_H / 2, 0);
        f.values = text;
        pic = draw(f, nil, WIN_W, WIN_H);
        struct magnifier m;
        int text_h;
        find_magnifier(pic, f, 1, &m, &values[n], &text_h);
        CHECK(values[n] > m.pixels.right - m.pixels.left);
        free(pic.pixels);
    }
    CHECK(info[0] > 0 && info[0] == info[1]);
    CHECK(histogram[0] > 0 && histogram[0] == histogram[1]);
    CHECK(values[0] == values[1]);
}

// Without memory for text or a histogram, the rest is still drawn.
static void test_without_text(NSString *source)
{
    Method method = class_getInstanceMethod([SivText class],
                                            @selector(textureFor:scale:));
    IMP old = method_setImplementation(method, imp_implementationWithBlock(
        ^id(id text, NSString *str, double scale) {
            (void)text;
            (void)str;
            (void)scale;
            return nil;
        }));
    SivRender *other = render;
    NSString *err;
    render = [[SivRender alloc] initWithDevice:device source:source error:&err];
    uint8_t colors[SIDE * SIDE][4];
    show_colors(colors);
    struct frame f = magnifier_at(10, 9, WIN_W / 2, WIN_H / 2, 0);
    f.info = f.histogram = @"M";
    struct picture pic = draw(f, @"M", WIN_W, WIN_H);
    struct magnifier m;
    magnifier_layout(&m, 96, WIN_W, WIN_H, f.cx, f.cy, 0, 0);
    const uint8_t *c = colors[9 * SIDE + 10];
    CHECK(is_rgb(cell_at(pic, &m, MAG_PIXELS / 2, MAG_PIXELS / 2), c[0], c[1],
                 c[2], 0));
    CHECK(is_gray(at(pic, 0, 0), 0, 0));
    free(pic.pixels);
    render = other;
    method_setImplementation(method, old);
}

static void test_broken_shader(void)
{
    NSString *err;
    CHECK(![[SivRender alloc] initWithDevice:device
                                      source:@"broken"
                                       error:&err]);
    CHECK(err.length > 0);
    err = nil;
    CHECK(![[SivRender alloc] initWithDevice:device source:@"" error:&err]);
    CHECK(err.length > 0);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_render SHADER\n");
        return 1;
    }
    @autoreleasepool {
        device = MTLCreateSystemDefaultDevice();
        if (!device) {
            fprintf(stderr, "there is no Metal device\n");
            return 1;
        }
        queue = [device newCommandQueue];
        NSString *source = [NSString stringWithContentsOfFile:@(argv[1])
                                                     encoding:
                                                         NSUTF8StringEncoding
                                                        error:nil];
        NSString *err = @"can't read the shader";
        if (source) {
            render = [[SivRender alloc] initWithDevice:device
                                                source:source
                                                 error:&err];
        }
        if (!render) {
            fprintf(stderr, "%s\n", err.UTF8String);
            return 1;
        }
        test_position();
        test_uneven_zoom();
        test_far_away();
        test_mipmaps();
        test_depths();
        test_upload();
        test_label();
        test_unusual_labels();
        test_label_in_flight();
        test_magnifier();
        test_magnifier_outside();
        test_magnifier_position();
        test_magnifier_lines();
        test_hidden();
        test_histogram();
        test_histogram_heights();
        test_histogram_channels();
        test_histogram_in_flight();
        test_info();
        test_fixed_width();
        test_without_text(source);
        test_broken_shader();
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
