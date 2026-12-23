// Draws into textures and checks the pixels.
//
//   test_render mac/src/shader.metal
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "render.h"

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

static struct picture draw(struct frame f, NSString *label, int w, int h)
{
    id<MTLTexture> target = make_target(w, h);
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    [render draw:&f label:label to:target in:commands];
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
        struct frame f = {true, cases[n].x, cases[n].y, cases[n].zoom,
                          cases[n].channel};
        struct picture pic = draw(f, @"", 64, 48);
        if (!CHECK(is_small(pic, f.x, f.y, cases[n].zoom, f.channel)))
            fprintf(stderr, "case %zu\n", n);
        free(pic.pixels);
    }

    // Nothing but black.
    struct picture pic = draw((struct frame){false, 0, 0, 1, 0}, @"", 64, 48);
    CHECK(is_small(pic, 100, 100, 1, 0));
    free(pic.pixels);
    [render setImage:nil linear:false];
    pic = draw((struct frame){true, 0, 0, 1, 0}, @"", 64, 48);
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
        struct picture pic = draw((struct frame){true, 0, 0, zoom, 0}, @"", 64,
                                  48);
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
        struct picture pic = draw((struct frame){true, -first * zoom, 0, zoom,
                                                 0}, @"", 64, 1);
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
        struct picture pic = draw((struct frame){true, 2, 3, 0.5, 0}, @"", 64,
                                  48);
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
        struct picture pic = draw((struct frame){true, 0, 0, 1, channel}, @"",
                                  64, 48);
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
            struct picture pic = draw((struct frame){true, 0, 0, 1, channel},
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
                struct picture pic = draw((struct frame){true, 0, 0, zoom, 0},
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
    struct picture pic = draw((struct frame){true, 0, 0, 10000, 0}, text, w,
                              h);
    while (l.w < w && !is_gray(at(pic, l.w, 0), 255, 0))
        l.w++;
    while (l.h < h && !is_gray(at(pic, 0, l.h), 255, 0))
        l.h++;
    free(pic.pixels);

    pic = draw((struct frame){false, 0, 0, 1, 0}, text, w, h);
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
    struct picture pic = draw((struct frame){true, 0, 0, 10000, 0}, @"\nb",
                              200, 150);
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
    struct frame f = {true, 0, 0, 10000, 0};
    id<MTLTexture> targets[2];
    id<MTLCommandBuffer> commands[2];
    NSString *texts[] = {@"MMMM", @"i"};
    for (int n = 0; n < 2; n++) {
        targets[n] = make_target(200, 150);
        commands[n] = [queue commandBuffer];
        [render draw:&f label:texts[n] to:targets[n] in:commands[n]];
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
        test_broken_shader();
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
