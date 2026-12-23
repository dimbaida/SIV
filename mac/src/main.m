#import <Carbon/Carbon.h> // only for the key codes
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include <math.h>
#include <stdbool.h>
#include <unistd.h>

#include "cursor.h"
#include "histogram_run.h"
#include "image.h"
#include "info.h"
#include "loader.h"
#include "panel.h"
#include "playlist.h"
#include "render.h"
#include "view.h"

// Same structure as win/src/main.c. All positions are in physical pixels from
// the top left corner of the window.
static struct {
    NSWindow *window;
    NSView *view;
    CAMetalLayer *layer;
    id<MTLCommandQueue> queue;
    SivRender *render; // nil until everything is set up
    SivLoader *loader;
    SivPlaylist *list;
    int direction; // of the last page key, to preload that way first

    // The image on screen. Differs from the current playlist entry while that
    // is still loading.
    NSString *shown_path;
    SivLoaded *shown;
    NSString *error; // why the current entry can't be shown
    bool loading;

    struct view pos;
    int win_w, win_h;
    int channel; // 0: RGB, 1-4: only R, G, B or A

    bool show_hist;
    bool hist_valid; // hist is for the shown image
    struct histogram hist;

    bool show_info;
    NSString *info_path; // which file info is about
    NSString *info;

    bool magnifier;
    bool magnifier_drawn; // in the last frame
    bool panning; // with the middle button
    NSPoint pan_pos; // up to where the image has followed the mouse
    bool zooming; // Cmd was held during the current scroll gesture
    bool in_menu;
    bool mouse_inside; // and the window is the key window
    NSPoint mouse;
    NSCursor *cross, *no_cursor;
} s;

// Filled on another thread, so wait for ready first.
static struct {
    dispatch_group_t ready;
    id<MTLDevice> device;
    SivRender *render;
    NSString *err;
} setup;

// Any number of these leads to one paint().
static void redraw(void)
{
    s.view.needsDisplay = YES;
}

static void fit_image(enum fit fit)
{
    s.pos.fit = fit; // also for the next image
    if (!s.shown)
        return;
    view_fit(&s.pos, fit, MAX(s.win_w, 1), MAX(s.win_h, 1), s.shown.img->w,
             s.shown.img->h);
    redraw();
}

// The image stays in place at window position x/y.
static void set_zoom(double zoom, double x, double y)
{
    if (!s.shown)
        return;
    view_set_zoom(&s.pos, fmin(fmax(zoom, ZOOM_MIN), ZOOM_MAX), x, y);
    redraw();
}

static void zoom_image(int steps, double x, double y)
{
    if (!s.shown || !steps)
        return;
    view_step(&s.pos, steps, x, y);
    redraw();
}

static void zoom_center(int steps)
{
    zoom_image(steps, s.win_w / 2.0, s.win_h / 2.0);
}

static void pan(double x, double y)
{
    if (!s.shown || (!x && !y))
        return;
    s.pos.x += x;
    s.pos.y += y;
    s.pos.fit = FIT_NONE;
    redraw();
}

static void update_wanted(void)
{
    int dir = s.direction < 0 ? -1 : 1;
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    for (NSNumber *offset in @[@0, @(dir), @(-dir)]) {
        NSString *path = [s.list peek:offset.intValue];
        if (path)
            [paths addObject:path];
    }
    if (s.shown_path)
        [paths addObject:s.shown_path];
    [s.loader want:paths];
}

static void set_shown(NSString *path, SivLoaded *res, id<MTLTexture> tex)
{
    s.shown_path = res ? path : nil;
    s.shown = res;
    s.hist_valid = false;
    [s.render setImage:tex linear:res && image_is_float(res.img)];
}

// Show the current playlist entry if it's ready, otherwise wait for the loader.
static void update_shown(void)
{
    NSString *path = [s.list peek:0];
    if (!path || !s.render)
        return;

    // Nothing may be held for longer, see loader.h.
    @autoreleasepool {
        SivLoaded *res = [s.loader get:path];
        s.loading = !res;
        s.error = nil;
        if (res && s.shown != res) {
            const struct image *img = res.img;
            id<MTLTexture> tex = res.texture;
            s.error = res.err;
            if (img && !tex) {
                // Make room for it first.
                set_shown(nil, nil, nil);
                tex = [s.render upload:img];
            }
            if (img && !tex) {
                s.error = @"not enough memory";
                img = NULL;
            }

            // Keep the position, to compare images of the same size.
            static int last_w, last_h;
            set_shown(path, img ? res : nil, tex);
            if (img && (s.pos.fit || img->w != last_w || img->h != last_h))
                fit_image(s.pos.fit == FIT_WINDOW ? FIT_WINDOW : FIT_SHRINK);
            if (img) {
                last_w = img->w;
                last_h = img->h;
            }
            s.window.title = [path.lastPathComponent
                stringByAppendingString:@" - SIV"];
        }
    }
    redraw();
}

static void open_path(NSString *path) // absolute
{
    if (!path.length)
        return;
    // Forget everything, because files could have changed on disk.
    set_shown(nil, nil, nil);
    s.info_path = nil;
    [s.loader want:@[]];
    // Listing the folder can take longer than loading.
    [s.loader want:@[path]];

    [s.list open:path];
    s.direction = 1;
    update_wanted();
    update_shown();
}

static void go(int offset, bool repeated)
{
    // While the key is held, wait for each image instead of skipping it.
    if (![s.list peek:offset] || (repeated && s.loading))
        return;
    s.list.pos += offset;
    s.direction = offset;
    update_wanted();
    update_shown();
}

static void set_channel(int channel)
{
    s.channel = channel;
    redraw();
}

static bool magnifier_visible(void)
{
    return s.magnifier && s.shown && s.mouse_inside && !s.panning;
}

// The magnifier comes with its own cursor, but only once it's drawn.
static void update_cursor(void)
{
    NSCursor *current = NSCursor.currentCursor;
    if (s.mouse_inside) {
        bool empty = magnifier_visible() && s.magnifier_drawn;
        [empty ? s.no_cursor : s.cross set];
    } else if (current == s.cross || current == s.no_cursor) {
        // Otherwise it's already that of whatever the mouse is over now.
        [NSCursor.arrowCursor set];
    }
}

static NSPoint to_pixels(NSPoint p) // from a position in the window
{
    p = [s.view convertPoint:p fromView:nil];
    double scale = s.layer.contentsScale;
    return NSMakePoint(p.x * scale, p.y * scale);
}

static NSPoint mouse_pos(NSEvent *event)
{
    return to_pixels(event.locationInWindow);
}

// over_window is false if something else is in front there.
static void set_mouse(NSPoint p, bool over_window)
{
    bool was_visible = magnifier_visible();
    s.mouse = p;
    // During a live resize, the cursor is that of the window's edge.
    s.mouse_inside = over_window && s.window.isKeyWindow && !s.in_menu &&
                     !s.view.inLiveResize && p.x >= 0 && p.y >= 0 &&
                     p.x < s.win_w && p.y < s.win_h;
    if (was_visible || magnifier_visible())
        redraw();
    update_cursor();
}

// Returns false if another window is in front at the mouse.
static bool ask_mouse(void)
{
    NSInteger front = [NSWindow windowNumberAtPoint:NSEvent.mouseLocation
                        belowWindowWithWindowNumber:0];
    bool over_window = front == s.window.windowNumber;
    set_mouse(to_pixels(s.window.mouseLocationOutsideOfEventStream),
              over_window);
    return over_window;
}

// For when something else than the mouse has moved, because then macOS sends
// nothing.
static void find_mouse(void)
{
    if (ask_mouse())
        return;
    // A panel or menu that was just closed can still be fading out.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2),
                   dispatch_get_main_queue(), ^{
        if (!s.mouse_inside)
            ask_mouse();
    });
}

// By position on the keyboard, whatever the layout.
static void on_key(int key, bool repeated)
{
    switch (key) {
    // The key left of 1. Which one it is depends on the keyboard.
    case kVK_ANSI_Grave: case kVK_ISO_Section:
        set_channel(0);
        break;
    case kVK_ANSI_1: case kVK_ANSI_Keypad1:
        set_channel(1);
        break;
    case kVK_ANSI_2: case kVK_ANSI_Keypad2:
        set_channel(2);
        break;
    case kVK_ANSI_3: case kVK_ANSI_Keypad3:
        set_channel(3);
        break;
    case kVK_ANSI_4: case kVK_ANSI_Keypad4:
        set_channel(4);
        break;
    case kVK_ANSI_I:
        if (!repeated) {
            s.magnifier = !s.magnifier;
            find_mouse();
            redraw();
        }
        break;
    case kVK_ANSI_H:
        if (!repeated) {
            s.show_hist = !s.show_hist;
            redraw();
        }
        break;
    case kVK_ANSI_O:
        if (!repeated) {
            s.show_info = !s.show_info;
            redraw();
        }
        break;
    case kVK_ANSI_F:
        fit_image(FIT_WINDOW);
        break;
    case kVK_ANSI_0: case kVK_ANSI_Keypad0:
        set_zoom(1, s.win_w / 2.0, s.win_h / 2.0);
        break;
    case kVK_ANSI_Equal: case kVK_ANSI_KeypadPlus:
        zoom_center(1);
        break;
    case kVK_ANSI_Minus: case kVK_ANSI_KeypadMinus:
        zoom_center(-1);
        break;
    case kVK_ANSI_Q:
        [NSApp terminate:nil];
        break;
    case kVK_PageUp: case kVK_LeftArrow:
        go(-1, repeated);
        break;
    case kVK_PageDown: case kVK_RightArrow:
        go(1, repeated);
        break;
    }
}

static void on_scroll(NSEvent *event)
{
    NSPoint p = mouse_pos(event);
    double y = event.scrollingDeltaY;
    if (!event.hasPreciseScrollingDeltas) {
        // Turning the wheel away zooms in, also with natural scrolling.
        if (event.directionInvertedFromDevice)
            y = -y;
        zoom_image((y > 0) - (y < 0), p.x, p.y);
        return;
    }

    // Once zooming, a gesture never pans, also if Cmd is released before the
    // fingers. Otherwise the image would slide away.
    bool cmd = event.modifierFlags & NSEventModifierFlagCommand;
    bool momentum = event.momentumPhase != NSEventPhaseNone;
    if (cmd) {
        s.zooming = true;
    } else if (event.phase & (NSEventPhaseBegan | NSEventPhaseMayBegin) ||
               (event.phase == NSEventPhaseNone && !momentum)) {
        s.zooming = false;
    }
    if (!s.zooming) {
        double scale = s.layer.contentsScale;
        pan(event.scrollingDeltaX * scale, y * scale);
    } else if (cmd && y && !momentum) {
        set_zoom(s.pos.zoom * exp2(y / 100), p.x, p.y);
    }
}

static NSString *format_label(void)
{
    static NSString *const channels[] = {
        @"RGB", @"Red", @"Green", @"Blue", @"Alpha",
    };
    static NSString *const depths[] = {
        [DEPTH_U8] = @"8-bit", [DEPTH_U16] = @"16-bit",
        [DEPTH_F16] = @"16-bit float", [DEPTH_F32] = @"32-bit float",
    };

    NSString *path = [s.list peek:0];
    if (!path)
        return @"Drop an image here\nor press Cmd+O";

    NSString *name = path.lastPathComponent;
    int pos = s.list.pos + 1, count = s.list.count;
    if (s.error || s.loading) {
        return [NSString stringWithFormat:@"%@\n%@\n%d/%d", name,
                         s.error ?: @"loading...", pos, count];
    }
    if (!s.shown)
        return @"";
    const struct image *img = s.shown.img;
    return [NSString stringWithFormat:@"%@\n%dx%d %@%@%@\n%@\n%.*f%%\n%d/%d",
                     name, img->w, img->h, depths[img->depth],
                     s.shown.note ? @", " : @"", s.shown.note ?: @"",
                     channels[s.channel], s.pos.zoom < 1 ? 1 : 0,
                     s.pos.zoom * 100, pos, count];
}

// Both are only computed when needed, so they cost nothing while hidden.
static void update_panels(void)
{
    if (s.show_hist && s.shown && !s.hist_valid) {
        s.hist_valid = histogram_compute(&s.hist, s.shown.img);
        if (s.hist_valid)
            [s.render setHistogram:&s.hist];
    }
    NSString *path = [s.list peek:0];
    if (s.show_info && path && ![s.info_path isEqualToString:path]) {
        s.info = info_read(path);
        s.info_path = path;
    }
}

static void paint(void)
{
    if (!s.render || !s.win_w || !s.win_h)
        return;
    update_panels();
    // This also works while the window is covered or minimized.
    id<CAMetalDrawable> drawable = [s.layer nextDrawable];
    if (!drawable) {
        // After waiting for one in vain, so not again at once.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                       dispatch_get_main_queue(), ^{ redraw(); });
        return;
    }

    struct frame f = {
        .show_image = s.shown,
        .zoom = s.pos.zoom,
        .channel = s.channel,
        .label = format_label(),
        .info = s.show_info && s.info_path ? s.info : nil,
    };
    view_origin(&s.pos, &f.x, &f.y);
    char text[512];
    if (s.show_hist && s.shown && s.hist_valid) {
        histogram_text(text, sizeof(text), s.shown.img, &s.hist);
        f.histogram = @(text);
    }
    if (magnifier_visible()) {
        // The window pixel that the mouse is in.
        f.cx = (int)floor(s.mouse.x);
        f.cy = (int)floor(s.mouse.y);
        view_pixel(&s.pos, f.cx, f.cy, &f.px, &f.py);
        magnifier_text(text, sizeof(text), s.shown.img, f.px, f.py);
        f.values = @(text);
    }
    s.magnifier_drawn = f.values;
    update_cursor();
    id<MTLCommandBuffer> commands = [s.queue commandBuffer];
    [s.render draw:&f to:drawable.texture in:commands];
    [commands commit];
    // Presented together with the new size of the window, so that the image
    // doesn't shake while resizing. See presentsWithTransaction.
    [commands waitUntilScheduled];
    [drawable present];
}

// For a new size of the window, or a screen with another scale.
static void resize(void)
{
    NSSize size = [s.view convertSizeToBacking:s.view.bounds.size];
    int w = (int)round(size.width), h = (int)round(size.height);
    double scale = s.window.backingScaleFactor;
    s.layer.contentsScale = scale;
    s.layer.drawableSize = CGSizeMake(MAX(w, 1), MAX(h, 1));
    [s.render setScale:scale];
    // Keeps the middle of the window in place, so it's right for both. The
    // first time, there is no old size, but the image still has to fit.
    view_resize(&s.pos, s.win_w, s.win_h, w, h, s.shown ? s.shown.img->w : 0,
                s.shown ? s.shown.img->h : 0);
    s.win_w = w;
    s.win_h = h;
    redraw();
}

@interface SivView : NSView
@end

@implementation SivView

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (self) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy =
            NSViewLayerContentsRedrawDuringViewResize;
        // Never stretched, even if a frame comes late.
        self.layerContentsPlacement = NSViewLayerContentsPlacementTopLeft;
        [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        [self addTrackingArea:[[NSTrackingArea alloc]
            initWithRect:NSZeroRect
                 options:NSTrackingMouseEnteredAndExited |
                         NSTrackingMouseMoved | NSTrackingCursorUpdate |
                         NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
                   owner:self
                userInfo:nil]];
    }
    return self;
}

- (CALayer *)makeBackingLayer
{
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    layer.colorspace = space;
    CGColorSpaceRelease(space);
    layer.opaque = YES;
    layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    layer.presentsWithTransaction = YES;
    return layer;
}

- (BOOL)isFlipped
{
    return YES;
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

// CAMetalLayer never leads to updateLayer.
- (void)displayLayer:(CALayer *)layer
{
    (void)layer;
    paint();
}

- (void)setFrameSize:(NSSize)size
{
    [super setFrameSize:size];
    if (self.window)
        resize();
}

- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    if (self.window) {
        resize();
        find_mouse();
    }
}

- (void)viewDidEndLiveResize
{
    [super viewDidEndLiveResize];
    find_mouse();
}

- (void)keyDown:(NSEvent *)event
{
    // Not passed on, because that beeps.
    if (!(event.modifierFlags & (NSEventModifierFlagCommand |
                                 NSEventModifierFlagControl |
                                 NSEventModifierFlagOption)))
        on_key(event.keyCode, event.isARepeat);
}

- (void)scrollWheel:(NSEvent *)event
{
    on_scroll(event);
}

- (void)magnifyWithEvent:(NSEvent *)event
{
    NSPoint p = mouse_pos(event);
    if (event.magnification)
        set_zoom(s.pos.zoom * (1 + event.magnification), p.x, p.y);
}

- (void)mouseEntered:(NSEvent *)event
{
    set_mouse(mouse_pos(event), true);
}

- (void)mouseExited:(NSEvent *)event
{
    set_mouse(mouse_pos(event), false);
}

- (void)mouseMoved:(NSEvent *)event
{
    set_mouse(mouse_pos(event), true);
}

// Not passed on, because that sets the arrow.
- (void)cursorUpdate:(NSEvent *)event
{
    set_mouse(mouse_pos(event), true);
}

// While a button is held, these come instead of mouseMoved:, also when the
// mouse is outside of the window.
- (void)mouseDragged:(NSEvent *)event
{
    set_mouse(mouse_pos(event), true);
}

- (void)rightMouseDragged:(NSEvent *)event
{
    set_mouse(mouse_pos(event), true);
}

- (void)otherMouseDragged:(NSEvent *)event
{
    NSPoint p = mouse_pos(event);
    if (event.buttonNumber == 2 && s.panning) {
        // Not from s.mouse, which also changes without a drag.
        pan(p.x - s.pan_pos.x, p.y - s.pan_pos.y);
        s.pan_pos = p;
    }
    set_mouse(p, true);
}

- (void)otherMouseDown:(NSEvent *)event
{
    if (event.buttonNumber != 2)
        return;
    s.panning = true;
    s.pan_pos = mouse_pos(event);
    set_mouse(s.pan_pos, true);
    redraw();
}

- (void)otherMouseUp:(NSEvent *)event
{
    if (event.buttonNumber != 2)
        return;
    s.panning = false;
    find_mouse();
}

static NSURL *dropped_file(id<NSDraggingInfo> info)
{
    return [info.draggingPasteboard
        readObjectsForClasses:@[NSURL.class]
                      options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]
        .firstObject;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info
{
    if (!dropped_file(info))
        return NSDragOperationNone;
    // Never to move it, because then the source could delete the file.
    NSDragOperation offered = info.draggingSourceOperationMask;
    return offered & NSDragOperationCopy ? NSDragOperationCopy :
           offered & NSDragOperationGeneric ? NSDragOperationGeneric :
           offered & NSDragOperationLink ? NSDragOperationLink :
                                           NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)info
{
    NSURL *url = dropped_file(info);
    if (!url)
        return NO;
    open_path(url.path);
    [NSApp activate];
    return YES;
}

@end

@interface SivApp : NSObject <NSApplicationDelegate, NSWindowDelegate,
                              NSOpenSavePanelDelegate>
@end

@implementation SivApp

static NSMenu *add_menu(NSString *title)
{
    NSMenuItem *item = [[NSMenuItem alloc] init];
    item.submenu = [[NSMenu alloc] initWithTitle:title];
    [NSApp.mainMenu addItem:item];
    return item.submenu;
}

static void create_menu(void)
{
    NSApp.mainMenu = [[NSMenu alloc] init];
    NSMenu *menu = add_menu(@"SIV");
    [menu addItemWithTitle:@"About SIV"
                    action:@selector(orderFrontStandardAboutPanel:)
             keyEquivalent:@""];
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"Hide SIV"
                    action:@selector(hide:)
             keyEquivalent:@"h"];
    [menu addItemWithTitle:@"Quit SIV"
                    action:@selector(terminate:)
             keyEquivalent:@"q"];

    menu = add_menu(@"File");
    [menu addItemWithTitle:@"Open..."
                    action:@selector(openDialog:)
             keyEquivalent:@"o"];
    [menu addItemWithTitle:@"Close"
                    action:@selector(performClose:)
             keyEquivalent:@"w"];

    menu = add_menu(@"Window");
    [menu addItemWithTitle:@"Minimize"
                    action:@selector(performMiniaturize:)
             keyEquivalent:@"m"];
    [menu addItemWithTitle:@"Zoom"
                    action:@selector(performZoom:)
             keyEquivalent:@""];
    [menu addItemWithTitle:@"Enter Full Screen"
                    action:@selector(toggleFullScreen:)
             keyEquivalent:@"f"]
        .keyEquivalentModifierMask =
        NSEventModifierFlagCommand | NSEventModifierFlagControl;
}

- (void)mouseLost:(NSNotification *)notification
{
    (void)notification;
    // The release of the button can go to somebody else.
    s.panning = false;
    set_mouse(s.mouse, false);
    redraw();
}

- (void)windowChanged:(NSNotification *)notification
{
    (void)notification;
    find_mouse();
}

- (void)menuOpened:(NSNotification *)notification
{
    s.in_menu = true;
    [self mouseLost:notification];
}

- (void)menuClosed:(NSNotification *)notification
{
    (void)notification;
    s.in_menu = false;
    find_mouse();
}

- (void)applicationWillFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    create_menu();
    NSWindow.allowsAutomaticWindowTabbing = NO;

    NSRect rect = NSMakeRect(0, 0, 1280, 800);
    s.window = [[NSWindow alloc]
        initWithContentRect:rect
                  styleMask:NSWindowStyleMaskTitled |
                            NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    s.window.releasedWhenClosed = NO; // ARC does that
    s.window.restorable = NO;
    s.window.tabbingMode = NSWindowTabbingModeDisallowed;
    s.window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    s.window.title = @"SIV";
    s.window.delegate = self;
    s.view = [[SivView alloc] initWithFrame:rect];
    s.layer = (CAMetalLayer *)s.view.layer;
    s.window.contentView = s.view;
    [s.window makeFirstResponder:s.view];
    [s.window center];

    s.cross = cursor_create();
    s.no_cursor = cursor_create_empty();
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    for (NSNotificationName name in @[
             NSWindowDidBecomeKeyNotification, NSWindowDidMoveNotification,
             NSWindowDidResizeNotification,
             NSWindowDidEnterFullScreenNotification,
             NSWindowDidExitFullScreenNotification,
         ]) {
        [center addObserver:self
                   selector:@selector(windowChanged:)
                       name:name
                     object:s.window];
    }
    [center addObserver:self
               selector:@selector(mouseLost:)
                   name:NSWindowDidResignKeyNotification
                 object:s.window];
    // Without this, the cursor would be empty over an open menu.
    [center addObserver:self
               selector:@selector(menuOpened:)
                   name:NSMenuDidBeginTrackingNotification
                 object:nil];
    [center addObserver:self
               selector:@selector(menuClosed:)
                   name:NSMenuDidEndTrackingNotification
                 object:nil];
}

// Comes before applicationDidFinishLaunching: if the app was started for it.
- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls
{
    (void)app;
    for (NSURL *url in urls) {
        // Can also be a web address.
        if (!url.isFileURL)
            continue;
        open_path(url.path);
        if (s.render)
            [s.window makeKeyAndOrderFront:nil]; // could be minimized
        return;
    }
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    dispatch_group_wait(setup.ready, DISPATCH_TIME_FOREVER);
    s.queue = [setup.device newCommandQueue];
    if (!setup.render || !s.queue) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = @"SIV can't draw with Metal.";
        alert.informativeText = setup.err ?: @"Metal is out of memory.";
        [alert runModal];
        exit(1);
    }
    s.layer.device = setup.device;
    s.render = setup.render;
    resize();
    update_shown();
    [s.window makeKeyAndOrderFront:nil];
    [NSApp activate];
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication *)app
{
    (void)app;
    return YES; // nothing is restored, but macOS complains without this
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    _exit(0); // without waiting for the loader
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    [NSApp terminate:nil];
}

- (void)openDialog:(id)sender
{
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.delegate = self;
    NSString *dir = [s.list peek:0].stringByDeletingLastPathComponent;
    if (dir)
        panel.directoryURL = [NSURL fileURLWithPath:dir isDirectory:YES];
    if ([panel runModal] == NSModalResponseOK)
        open_path(panel.URL.path);
}

// Folders have to stay enabled, or they couldn't be opened.
- (BOOL)panel:(id)sender shouldEnableURL:(NSURL *)url
{
    (void)sender;
    NSURL *file = [NSURL
        URLByResolvingAliasFileAtURL:url
                             options:NSURLBookmarkResolutionWithoutUI |
                                     NSURLBookmarkResolutionWithoutMounting
                               error:nil] ?: url;
    NSDictionary *values = [file resourceValuesForKeys:@[
        NSURLIsDirectoryKey, NSURLIsPackageKey,
    ] error:nil];
    if ([values[NSURLIsDirectoryKey] boolValue])
        return ![values[NSURLIsPackageKey] boolValue];
    return image_format(file.fileSystemRepresentation) != FORMAT_NONE;
}

@end

// Can be called from any thread.
static void create_render(void)
{
    setup.device = MTLCreateSystemDefaultDevice();
    if (!setup.device) {
        setup.err = @"Metal is not available.";
        return;
    }
    NSString *path = [NSBundle.mainBundle.resourcePath
        stringByAppendingPathComponent:@"shader.metal"];
    NSError *error;
    NSString *source = [NSString stringWithContentsOfFile:path
                                                 encoding:NSUTF8StringEncoding
                                                    error:&error];
    if (!source) {
        setup.err = error.localizedDescription;
        return;
    }
    NSString *err;
    setup.render = [[SivRender alloc] initWithDevice:setup.device
                                              source:source
                                               error:&err];
    setup.err = err;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        s.pos = (struct view){.zoom = 1, .fit = FIT_SHRINK};
        s.list = [[SivPlaylist alloc] init];

        // Compile the shader and decode while the window is being set up.
        setup.ready = dispatch_group_create();
        dispatch_group_async(
            setup.ready,
            dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0),
            ^{ create_render(); });
        s.loader = [[SivLoader alloc]
            initWithUpload:^id(const struct image *img) {
                dispatch_group_wait(setup.ready, DISPATCH_TIME_FOREVER);
                return [setup.render upload:img];
            }
            done:^{
                if (s.loading) {
                    update_shown();
                    update_wanted(); // drops the previous image
                }
            }];

        // The system adds some that start with "-".
        int n = 1;
        while (n < argc && argv[n][0] == '-')
            n++;
        if (n < argc && argv[n][0]) {
            open_path([NSURL fileURLWithFileSystemRepresentation:argv[n]
                                                     isDirectory:NO
                                                   relativeToURL:nil].path);
        }

        // Before it asks whether to reopen windows after a crash.
        [NSUserDefaults.standardUserDefaults
            registerDefaults:@{@"ApplePersistenceIgnoreState": @YES}];
        static SivApp *app; // because the delegate is a weak reference
        app = [[SivApp alloc] init];
        NSApplication.sharedApplication.delegate = app;
        [NSApp run];
    }
    return 0;
}
