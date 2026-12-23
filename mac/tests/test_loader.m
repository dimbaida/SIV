// Tests listing a folder, loading in the background, and counting a histogram
// on several threads.
//
//   test_loader mac/tests/samples TEMP
//       TEMP is an empty folder for files.
//
// Images are told apart by their width.
#import <Foundation/Foundation.h>

#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "histogram_run.h"
#include "loader.h"
#include "playlist.h"

static atomic_int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_loader.m:%d: %s\n", line, text);
        failed++;
    }
    return ok;
}

static NSString *temp;

static NSString *in_temp(NSString *name)
{
    return [temp stringByAppendingPathComponent:name];
}

static void write_file(NSString *path, const void *data, size_t size)
{
    // Not fileSystemRepresentation, which changes the Unicode form.
    int f = open(path.UTF8String, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (!CHECK(f >= 0))
        return;
    CHECK(write(f, data, size) == (ssize_t)size);
    close(f);
}

static NSString *make_folder(NSString *name)
{
    NSString *path = in_temp(name);
    CHECK(!mkdir(path.UTF8String, 0777));
    return path;
}

static NSString *make_file(NSString *dir, NSString *name)
{
    NSString *path = [dir stringByAppendingPathComponent:name];
    write_file(path, "", 0);
    return path;
}

// Every character counts, also its Unicode form.
static void check_list(SivPlaylist *list, NSArray<NSString *> *want, int pos)
{
    NSMutableArray<NSString *> *names = [NSMutableArray array];
    for (int n = 0; n < list.count; n++)
        [names addObject:[list peek:n - list.pos].lastPathComponent];
    if (!CHECK([names isEqualToArray:want]))
        fprintf(stderr, "%s\n", names.description.UTF8String);
    CHECK(list.pos == pos);
    CHECK(![list peek:-list.pos - 1]);
    CHECK(![list peek:list.count - list.pos]);
}

static void test_list(void)
{
    NSString *dir = make_folder(@"list");
    NSArray *images = @[@"IMG1.PNG", @"img9.png", @"img10.png"];
    for (NSString *name in @[@"img10.png", @"img9.png", @"IMG1.PNG", @"a.txt",
                             @".hidden.png", @"notes.txt"])
        make_file(dir, name);
    CHECK(!mkdir([dir stringByAppendingPathComponent:@"dir.png"].UTF8String,
                 0777));

    CHECK(!mkfifo([dir stringByAppendingPathComponent:@"pipe.png"].UTF8String,
                  0666));

    SivPlaylist *list = [[SivPlaylist alloc] init];
    CHECK(list.count == 0 && ![list peek:0]);
    NSString *path = [dir stringByAppendingPathComponent:@"img9.png"];
    [list open:path];
    check_list(list, images, 1);
    CHECK([[list peek:0] isEqualToString:path]);
    CHECK([[list peek:1].lastPathComponent isEqualToString:@"img10.png"]);
    list.pos = 0;
    CHECK([[list peek:0].lastPathComponent isEqualToString:@"IMG1.PNG"]);

    // From the list itself, which is replaced meanwhile.
    [list open:[list peek:2]];
    check_list(list, images, 2);

    // These are only listed when they are opened.
    [list open:[dir stringByAppendingPathComponent:@"notes.txt"]];
    check_list(list, [images arrayByAddingObject:@"notes.txt"], 3);
    [list open:[dir stringByAppendingPathComponent:@".hidden.png"]];
    check_list(list, [@[@".hidden.png"] arrayByAddingObjectsFromArray:images],
               0);
    [list open:[dir stringByAppendingPathComponent:@"dir.png"]];
    check_list(list, [@[@"dir.png"] arrayByAddingObjectsFromArray:images], 0);
}

static void test_links(void)
{
    NSString *dir = make_folder(@"links");
    NSString *file = make_file(dir, @"a.png");
    CHECK(!symlink("a.png", [dir stringByAppendingPathComponent:@"b.png"]
                                .UTF8String));
    CHECK(!symlink(".", [dir stringByAppendingPathComponent:@"folder.png"]
                            .UTF8String));
    CHECK(!symlink("no", [dir stringByAppendingPathComponent:@"broken.png"]
                             .UTF8String));
    SivPlaylist *list = [[SivPlaylist alloc] init];
    [list open:file];
    check_list(list, @[@"a.png", @"b.png"], 0);
    [list open:[dir stringByAppendingPathComponent:@"b.png"]];
    check_list(list, @[@"a.png", @"b.png"], 1);
}

// With Finder's flag. A link has a flag of its own.
static void test_hidden(void)
{
    NSString *dir = make_folder(@"hidden");
    NSString *file = make_file(dir, @"a.png");
    NSString *hidden = make_file(dir, @"b.png");
    NSString *shown_link = [dir stringByAppendingPathComponent:@"c.png"];
    NSString *hidden_link = [dir stringByAppendingPathComponent:@"d.png"];
    CHECK(!symlink("b.png", shown_link.UTF8String));
    CHECK(!symlink("a.png", hidden_link.UTF8String));
    CHECK(!chflags(hidden.UTF8String, UF_HIDDEN));
    CHECK(!lchflags(hidden_link.UTF8String, UF_HIDDEN));

    SivPlaylist *list = [[SivPlaylist alloc] init];
    [list open:file];
    check_list(list, @[@"a.png", @"c.png"], 0);
    [list open:hidden];
    check_list(list, @[@"a.png", @"b.png", @"c.png"], 1);
    [list open:hidden_link];
    check_list(list, @[@"a.png", @"c.png", @"d.png"], 2);
}

static void test_unicode(void)
{
    // The first two letters of the name have a second form each.
    NSString *name = @"\u0457\u0439\u0436\u0430\u043a.png";
    NSString *composed = name.precomposedStringWithCanonicalMapping;
    NSString *decomposed = name.decomposedStringWithCanonicalMapping;
    CHECK(![composed isEqualToString:decomposed]);

    SivPlaylist *list = [[SivPlaylist alloc] init];
    NSString *dir = make_folder(@"decomposed");
    make_file(dir, @"a.png");
    make_file(dir, decomposed);
    [list open:[dir stringByAppendingPathComponent:composed]];
    check_list(list, @[@"a.png", decomposed], 1);
    [list open:[dir stringByAppendingPathComponent:decomposed]];
    check_list(list, @[@"a.png", decomposed], 1);

    dir = make_folder(@"composed");
    make_file(dir, @"a.png");
    make_file(dir, composed);
    [list open:[dir stringByAppendingPathComponent:decomposed]];
    check_list(list, @[@"a.png", composed], 1);
}

static void test_case(void)
{
    NSString *dir = make_folder(@"case");
    make_file(dir, @"a.png");
    make_file(dir, @"b.png");
    SivPlaylist *list = [[SivPlaylist alloc] init];
    [list open:[dir stringByAppendingPathComponent:@"B.PNG"]];
    if (!pathconf(dir.UTF8String, _PC_CASE_SENSITIVE)) {
        check_list(list, @[@"a.png", @"b.png"], 1);

        // One letter can be the same as two.
        dir = make_folder(@"letters");
        make_file(dir, @"\u1fb3.png");
        make_file(dir, @"stra\u00dfe.png");
        [list open:[dir stringByAppendingPathComponent:@"STRASSE.PNG"]];
        check_list(list, @[@"stra\u00dfe.png", @"\u1fb3.png"], 0);
        [list open:[dir stringByAppendingPathComponent:
                            @"\u0391\u0399.png"]];
        check_list(list, @[@"stra\u00dfe.png", @"\u1fb3.png"], 1);

        // The same file, so only the names tell which one was opened.
        dir = make_folder(@"hard links");
        NSString *file = make_file(dir, @"b.png");
        for (NSString *name in @[@"a.png", @"c.png"]) {
            CHECK(!link(file.UTF8String,
                        [dir stringByAppendingPathComponent:name].UTF8String));
        }
        CHECK(!symlink("b.png", [dir stringByAppendingPathComponent:@"d.png"]
                                    .UTF8String));
        int pos = 0;
        for (NSString *name in @[@"A.PNG", @"B.PNG", @"C.PNG", @"D.PNG"]) {
            [list open:[dir stringByAppendingPathComponent:name]];
            check_list(list, @[@"a.png", @"b.png", @"c.png", @"d.png"], pos++);
        }
        return;
    }

    // Another file, first missing and then with both names.
    CHECK(list.count == 3);
    CHECK([[list peek:0].lastPathComponent isEqualToString:@"B.PNG"]);
    make_file(dir, @"B.PNG");
    for (NSString *name in @[@"b.png", @"B.PNG"]) {
        [list open:[dir stringByAppendingPathComponent:name]];
        CHECK(list.count == 3);
        CHECK([[list peek:0].lastPathComponent isEqualToString:name]);
    }
}

static void test_not_listed(void)
{
    SivPlaylist *list = [[SivPlaylist alloc] init];
    NSString *dir = make_folder(@"closed");
    NSString *path = make_file(dir, @"b.png");
    make_file(dir, @"a.png");
    // Files can be opened, but not listed. Back at once, to not leave a folder
    // that can't be deleted.
    CHECK(!chmod(dir.UTF8String, 0100));
    [list open:path];
    CHECK(!chmod(dir.UTF8String, 0777));
    check_list(list, @[@"b.png"], 0);
    CHECK([[list peek:0] isEqualToString:path]);

    path = [make_folder(@"empty") stringByAppendingPathComponent:@"no.png"];
    [list open:path];
    check_list(list, @[@"no.png"], 0);
    CHECK([[list peek:0] isEqualToString:path]);

    path = in_temp(@"no folder/no.png");
    [list open:path];
    check_list(list, @[@"no.png"], 0);
    CHECK([[list peek:0] isEqualToString:path]);
}

// Paths that can't be handed to C.
static NSArray<NSString *> *invalid_paths(void)
{
    unichar half = 0xd83d, zero = 0;
    NSString *start = in_temp(@"a");
    return @[
        @"",
        [start stringByAppendingFormat:@"%@.png",
            [NSString stringWithCharacters:&half length:1]],
        [start stringByAppendingFormat:@"%@.png",
            [NSString stringWithCharacters:&zero length:1]],
        [[start stringByAppendingString:
            [NSString stringWithCharacters:&half length:1]]
            stringByAppendingPathComponent:@"b.png"],
        [start stringByAppendingFormat:@"%@/b.png",
            [NSString stringWithCharacters:&zero length:1]],
        [start stringByPaddingToLength:5000
                            withString:@"a"
                       startingAtIndex:0],
    ];
}

static void test_invalid(void)
{
    SivPlaylist *list = [[SivPlaylist alloc] init];
    for (NSString *path in invalid_paths()) {
        [list open:path];
        // Loading either shows an error. Only the name could be a file in the
        // working directory.
        NSString *listed = [list peek:0];
        CHECK([listed isEqualToString:path] || [listed isEqualToString:@""]);
    }
}

// Counts how many exist, and where they are freed.
static atomic_int textures, most_textures, freed_on_main;

@interface TestTexture : NSObject
@end

@implementation TestTexture

- (instancetype)init
{
    self = [super init];
    int now = ++textures;
    if (now > most_textures)
        most_textures = now; // only the loader thread gets here
    return self;
}

- (void)dealloc
{
    freed_on_main += pthread_main_np();
    textures--;
}

@end

// Widths in the order they were uploaded.
static NSMutableArray<NSNumber *> *uploads;
static int done_count; // main thread only
// Upload of this width waits, to change something while the loader is busy.
static atomic_int gate_width;
static dispatch_semaphore_t gate_reached, gate_open;

static NSArray<NSNumber *> *take_uploads(void)
{
    @synchronized (uploads) {
        NSArray *res = [uploads copy];
        [uploads removeAllObjects];
        return res;
    }
}

static SivLoader *make_loader(void)
{
    return [[SivLoader alloc]
        initWithUpload:^id(const struct image *img) {
            CHECK(!pthread_main_np());
            @synchronized (uploads) {
                [uploads addObject:@(img->w)];
            }
            if (img->w == gate_width) {
                gate_width = 0;
                dispatch_semaphore_signal(gate_reached);
                dispatch_semaphore_wait(gate_open, DISPATCH_TIME_FOREVER);
            }
            // In the pool of the loader thread, like most objects from Metal.
            return (__bridge id)CFAutorelease(
                CFBridgingRetain([[TestTexture alloc] init]));
        }
        done:^{
            if (CHECK(pthread_main_np()))
                done_count++;
        }];
}

// Only ends the test if something hangs, so it can be long.
#define LIMIT 60

static void wait_until(bool (^cond)(void), int line)
{
    CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + LIMIT;
    while (1) {
        @autoreleasepool {
            if (cond())
                return;
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, true);
        }
        if (CFAbsoluteTimeGetCurrent() > end) {
            fprintf(stderr, "test_loader.m:%d: waited too long\n", line);
            exit(1);
        }
    }
}

#define WAIT(cond) wait_until(^bool { return cond; }, __LINE__)

static void wait_gate(void)
{
    if (dispatch_semaphore_wait(gate_reached, dispatch_time(
            DISPATCH_TIME_NOW, LIMIT * (int64_t)NSEC_PER_SEC))) {
        fprintf(stderr, "the upload didn't start\n");
        exit(1);
    }
}

// Runs what is already queued for the main thread, and returns how many images
// were finished since the last time.
static int take_done(void)
{
    __block bool reached = false;
    dispatch_async(dispatch_get_main_queue(), ^{
        reached = true;
    });
    WAIT(reached);
    int res = done_count;
    done_count = 0;
    return res;
}

// No result may stay in the pool of the caller, or it would be freed there.
static bool is_finished(SivLoader *loader, NSString *path)
{
    @autoreleasepool {
        return [loader get:path] != nil;
    }
}

static int width_of(SivLoader *loader, NSString *path)
{
    @autoreleasepool {
        SivLoaded *res = [loader get:path];
        return res && res.img ? res.img->w : 0;
    }
}

static NSString *make_image(int w, int h)
{
    uint8_t header[18] = {
        [2] = 2, [12] = w & 255, w >> 8, h & 255, h >> 8, 24,
    };
    NSMutableData *data = [NSMutableData dataWithBytes:header length:18];
    data.length += (size_t)w * h * 3;
    memset((char *)data.mutableBytes + 18, w & 255, (size_t)w * h * 3);
    NSString *path = in_temp([NSString stringWithFormat:@"%dx%d.tga", w, h]);
    write_file(path, data.bytes, data.length);
    return path;
}

// Every test ends with this, so that the next one can count from zero.
static void finish(SivLoader *loader)
{
    [loader want:@[]];
    WAIT(textures == 0);
    CHECK(freed_on_main == 0);
    take_done();
    take_uploads();
}

#define FILES 10

static NSString *files[FILES]; // the width is the index + 1

static void test_order(void)
{
    SivLoader *loader = make_loader();
    gate_width = 1;
    [loader want:@[files[0]]];
    wait_gate();
    CHECK(!is_finished(loader, files[0]));
    // The one being loaded is the least important now.
    [loader want:@[files[3], files[1], files[2], files[0]]];
    dispatch_semaphore_signal(gate_open);

    for (int n = 0; n < 4; n++) {
        WAIT(done_count > n);
        CHECK(is_finished(loader, files[(int[]){0, 3, 1, 2}[n]]));
    }
    CHECK(take_done() == 4);
    CHECK([take_uploads() isEqualToArray:(@[@1, @4, @2, @3])]);
    for (int n = 0; n < 4; n++)
        CHECK(width_of(loader, files[n]) == n + 1);

    // Finished ones are kept, in any order.
    @autoreleasepool {
        SivLoaded *old = [loader get:files[2]];
        [loader want:@[files[2], files[0], files[4]]];
        CHECK([loader get:files[2]] == old);
        CHECK(is_finished(loader, files[0]));
        CHECK(!is_finished(loader, files[1]));
    }
    WAIT(is_finished(loader, files[4]));
    CHECK(take_done() == 1);
    CHECK([take_uploads() isEqualToArray:@[@5]]);

    // Only the first four different ones are loaded.
    [loader want:@[files[5], files[5], files[6], files[5], files[7], files[8],
                   files[9]]];
    WAIT(is_finished(loader, files[8]));
    [loader want:@[files[8], files[0]]];
    WAIT(is_finished(loader, files[0]));
    CHECK(take_done() == 5);
    CHECK([take_uploads() isEqualToArray:(@[@6, @7, @8, @9, @1])]);

    finish(loader);
}

static void test_dropped(void)
{
    SivLoader *loader = make_loader();

    // While it's being loaded.
    gate_width = 1;
    [loader want:@[files[0], files[1]]];
    wait_gate();
    [loader want:@[files[2]]];
    dispatch_semaphore_signal(gate_open);
    WAIT(is_finished(loader, files[2]));
    CHECK(!is_finished(loader, files[0]));
    CHECK(!is_finished(loader, files[1]));
    CHECK(take_done() == 1);
    CHECK([take_uploads() isEqualToArray:(@[@1, @3])]);
    WAIT(textures == 1);
    // Results of dropped ones aren't kept for later either.
    gate_width = 1;
    [loader want:@[files[2], files[0]]];
    wait_gate();
    CHECK(!is_finished(loader, files[0]));
    dispatch_semaphore_signal(gate_open);
    WAIT(is_finished(loader, files[0]));
    CHECK(take_done() == 1);
    CHECK([take_uploads() isEqualToArray:@[@1]]);

    // After it's finished, while there is nothing else to do.
    __weak SivLoaded *weak;
    @autoreleasepool {
        weak = [loader get:files[0]];
        CHECK(weak);
    }
    [loader want:@[files[2]]];
    CHECK(!is_finished(loader, files[0]));
    // Not waiting for weak, because reading it holds the object for a moment.
    WAIT(textures == 1);
    CHECK(!weak);
    CHECK(is_finished(loader, files[2]));

    finish(loader);
}

// Dropped and wanted again while it's being loaded, like when a file is opened
// again because it has changed.
static void test_reopened(void)
{
    SivLoader *loader = make_loader();
    NSString *path = make_image(30, 3);
    gate_width = 30;
    [loader want:@[path]];
    wait_gate();
    NSMutableData *data = [NSMutableData dataWithContentsOfFile:path];
    memset((char *)data.mutableBytes + 18, 99, data.length - 18);
    CHECK([data writeToFile:path atomically:NO]);
    [loader want:@[]];
    [loader want:@[path]];
    dispatch_semaphore_signal(gate_open);
    WAIT(is_finished(loader, path));
    @autoreleasepool {
        const uint8_t *p = [loader get:path].img->pixels;
        CHECK(p[0] == 99);
    }
    CHECK(take_done() == 1);
    CHECK([take_uploads() isEqualToArray:(@[@30, @30])]);

    finish(loader);
}

// What the app still holds must not be freed.
static void test_held(void)
{
    SivLoader *loader = make_loader();
    @autoreleasepool {
        [loader want:@[files[4]]];
        WAIT(is_finished(loader, files[4]));
        SivLoaded *held = [loader get:files[4]];
        [loader want:@[]];
        [loader want:@[files[5]]];
        WAIT(is_finished(loader, files[5]));
        const uint8_t *p = held.img->pixels;
        CHECK(held.img->w == 5 && p[0] == 5 && p[3] == 255);
        CHECK(held.texture);
    }
    // The first one was released here last.
    WAIT(textures == 1);
    freed_on_main = 0;
    finish(loader);
}

static void test_many_changes(void)
{
    SivLoader *loader = make_loader();
    most_textures = 0;
    for (int n = 0; n < 200; n++) {
        @autoreleasepool {
            NSString *path = files[n % FILES];
            [loader want:@[path, files[(n + 1) % FILES],
                           files[(n + 9) % FILES], files[(n + 8) % FILES]]];
            // First without a break, then like holding a key, which waits for
            // each image.
            if (n >= 100)
                WAIT(is_finished(loader, path));
        }
    }
    // These were wanted last.
    for (int n = 7; n <= 10; n++)
        WAIT(is_finished(loader, files[n % FILES]));
    for (int n = 0; n < FILES; n++) {
        bool wanted = n == 0 || n >= 7;
        CHECK(width_of(loader, files[n]) == (wanted ? n + 1 : 0));
    }
    WAIT(textures == 4);
    if (!CHECK(most_textures <= LOADER_SLOTS))
        fprintf(stderr, "%d existed\n", most_textures);

    finish(loader);
}

static void test_errors(const char *samples)
{
    SivLoader *loader = make_loader();
    NSString *missing = in_temp(@"missing.png");
    NSString *text = in_temp(@"text.txt");
    write_file(text, "text", 4);
    [loader want:@[missing, text, files[0]]];
    WAIT(is_finished(loader, files[0]));
    CHECK(take_done() == 3);
    @autoreleasepool {
        for (NSString *path in @[missing, text]) {
            SivLoaded *res = [loader get:path];
            CHECK(res && !res.img && !res.texture && res.err.length > 0);
        }
        CHECK(![loader get:files[0]].err);
    }
    CHECK([take_uploads() isEqualToArray:@[@1]]);

    NSString *cmyk = [@(samples) stringByAppendingPathComponent:@"cmyk.tif"];
    NSString *rgb = [@(samples) stringByAppendingPathComponent:@"rgb8.png"];
    [loader want:@[cmyk, rgb]];
    WAIT(is_finished(loader, rgb));
    @autoreleasepool {
        CHECK([loader get:cmyk].img && [loader get:cmyk].note.length > 0);
        CHECK([loader get:rgb].img && ![loader get:rgb].note);
    }
    CHECK(take_done() == 2);

    for (NSString *path in invalid_paths()) {
        [loader want:@[path]];
        WAIT(is_finished(loader, path));
        @autoreleasepool {
            SivLoaded *res = [loader get:path];
            CHECK(!res.img && res.err.length > 0);
        }
    }
    CHECK(take_done() == (int)invalid_paths().count);
    finish(loader);
}

static void test_upload_limit(void)
{
    size_t old = loader_upload_max;
    CHECK(old == 512 * 1024 * 1024);
    NSString *fits = make_image(20, 10), *larger = make_image(21, 10);
    loader_upload_max = 20 * 10 * 4;
    SivLoader *loader = make_loader();
    [loader want:@[larger, fits]];
    WAIT(is_finished(loader, fits));
    @autoreleasepool {
        CHECK([loader get:larger].img && ![loader get:larger].texture);
        CHECK([loader get:fits].texture);
    }
    CHECK([take_uploads() isEqualToArray:@[@20]]);
    CHECK(take_done() == 2);
    finish(loader);
    loader_upload_max = old;

    // The block can fail.
    loader = [[SivLoader alloc]
        initWithUpload:^id(const struct image *img) {
            (void)img;
            return nil;
        }
        done:^{
            done_count++;
        }];
    [loader want:@[fits]];
    WAIT(is_finished(loader, fits));
    CHECK([loader get:fits].img && ![loader get:fits].texture);
    CHECK(take_done() == 1);
}

static size_t used_memory(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (!CHECK(!task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info,
                          &count)))
        return 0;
    return info.phys_footprint;
}

// Loads 800 MB. The limit is far from that, and also from the 256 MB that the
// address sanitizer keeps after they are freed.
static void test_memory(void)
{
    NSString *large[2] = {make_image(1000, 1000), make_image(1001, 1000)};
    SivLoader *loader = make_loader();
    size_t before = used_memory();
    for (int n = 0; n < 200; n++) {
        NSString *path = large[n % 2];
        [loader want:@[path]];
        WAIT(is_finished(loader, path));
    }
    [loader want:@[]];
    WAIT(textures == 0);
    // Finishes after everything was freed.
    [loader want:@[files[0]]];
    WAIT(is_finished(loader, files[0]));
    size_t after = used_memory();
    if (!CHECK(after < before + 400000000))
        fprintf(stderr, "%zu bytes before, %zu after\n", before, after);
    finish(loader);
}

// The same as on a single thread, for an image with 100 bands or more.
static void test_histogram(void)
{
    static const enum image_depth depths[] = {
        DEPTH_U8, DEPTH_U16, DEPTH_F16, DEPTH_F32,
    };
    for (int n = 0; n < 4; n++) {
        struct image *img = image_alloc(301, 6500, depths[n]);
        if (!img)
            abort();
        // Any bits are a value, also NaN and infinity.
        uint32_t *bits = img->pixels, v = 1;
        size_t size = (size_t)img->w * img->h * image_pixel_size(img);
        for (size_t i = 0; i < size / 4; i++) {
            v = v * 1664525 + 1013904223;
            bits[i] = v ^ v >> 16;
        }
        CHECK(hist_bands(img) >= 100);

        struct hist_part *part = hist_part_create(img);
        if (!part)
            abort();
        for (int band = 0; band < hist_bands(img); band++)
            hist_part_count(part, img, band);
        static struct histogram want, hist;
        hist_part_finish(part, img, &want);
        hist_part_free(part);
        for (int i = 0; i < 5; i++) {
            memset(&hist, 0, sizeof(hist));
            CHECK(histogram_compute(&hist, img));
            CHECK(!memcmp(&hist, &want, sizeof(hist)));
        }
        image_free(img);
    }
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: test_loader SAMPLES TEMP\n");
        return 1;
    }
    @autoreleasepool {
        temp = @(argv[2]);
        test_list();
        test_links();
        test_hidden();
        test_unicode();
        test_case();
        test_not_listed();
        test_invalid();

        uploads = [NSMutableArray array];
        gate_reached = dispatch_semaphore_create(0);
        gate_open = dispatch_semaphore_create(0);
        for (int n = 0; n < FILES; n++)
            files[n] = make_image(n + 1, 3);
        test_order();
        test_dropped();
        test_reopened();
        test_held();
        test_many_changes();
        test_errors(argv[1]);
        test_upload_limit();
        test_memory();
        test_histogram();
    }
    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
