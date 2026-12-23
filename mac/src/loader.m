#include <limits.h>

#include "image_load.h"
#include "loader.h"

size_t loader_upload_max = (size_t)512 << 20;

@implementation SivLoaded

- (instancetype)initWithImage:(struct image *)img
                      texture:(id)texture
                         note:(const char *)note
                          err:(NSString *)err
{
    self = [super init];
    if (self) {
        _img = img;
        _texture = texture;
        _note = note ? @(note) : nil;
        _err = err;
    }
    return self;
}

- (void)dealloc
{
    image_free((struct image *)_img);
}

@end

@implementation SivLoader {
    id (^_upload)(const struct image *img);
    void (^_done)(void);

    NSCondition *_lock; // signaled when there is something to do
    // --- protected by _lock
    NSString *_paths[LOADER_SLOTS]; // by priority
    SivLoaded *_results[LOADER_SLOTS]; // nil if not finished
    // New whenever a path is newly wanted. The file can have changed since it
    // was wanted before, so what was loaded for another number is too old.
    uint64_t _numbers[LOADER_SLOTS];
    uint64_t _last_number;
    NSMutableArray<SivLoaded *> *_trash;
}

- (instancetype)initWithUpload:(id (^)(const struct image *img))upload
                          done:(void (^)(void))done
{
    self = [super init];
    if (self) {
        _upload = upload;
        _done = done;
        _lock = [[NSCondition alloc] init];
        _trash = [[NSMutableArray alloc] init];

        NSThread *thread = [[NSThread alloc] initWithBlock:^{
            while (1) {
                @autoreleasepool {
                    [self work];
                }
            }
        }];
        // As much as the main thread has. The default is only 512 KB.
        thread.stackSize = 8 << 20;
        // Somebody waits for the first image.
        thread.qualityOfService = NSQualityOfServiceUserInitiated;
        [thread start];
    }
    return self;
}

// Call these three with the lock held.
- (int)find:(NSString *)path
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if ([_paths[n] isEqualToString:path])
            return n;
    }
    return -1;
}

- (int)findNumber:(uint64_t)number
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (_paths[n] && _numbers[n] == number)
            return n;
    }
    return -1;
}

- (int)nextJob
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (_paths[n] && !_results[n])
            return n;
    }
    return -1;
}

// Waits for one thing to do and does it. Nothing may be held while waiting, or
// it couldn't be freed.
- (void)work
{
    int job;
    NSString *path = nil;
    uint64_t number = 0;
    NSMutableArray<SivLoaded *> *trash = nil;

    [_lock lock];
    while ((job = [self nextJob]) < 0 && !_trash.count)
        [_lock wait];
    if (_trash.count) {
        trash = _trash;
        _trash = [[NSMutableArray alloc] init];
    } else {
        path = _paths[job];
        number = _numbers[job];
    }
    [_lock unlock];

    // Before loading more, so that there are never more than LOADER_SLOTS.
    if (trash)
        [trash removeAllObjects];
    else
        [self load:path number:number];
}

- (void)load:(NSString *)path number:(uint64_t)number
{
    char str[PATH_MAX], err[256] = "invalid path";
    const char *note = NULL;
    struct image *img = NULL;
    if ([path getFileSystemRepresentation:str maxLength:sizeof(str)])
        img = image_load(str, &note, err, sizeof(err));

    // Can be dropped at any time while unlocked.
    [_lock lock];
    bool wanted = [self findNumber:number] >= 0;
    [_lock unlock];

    id texture = nil;
    if (img && wanted &&
        (size_t)img->w * img->h * image_pixel_size(img) <= loader_upload_max)
        texture = _upload(img);
    SivLoaded *res = [[SivLoaded alloc]
        initWithImage:img
              texture:texture
                 note:note
                  err:img ? nil : @(err)];

    [_lock lock];
    int n = [self findNumber:number];
    if (n >= 0) {
        _results[n] = res;
        dispatch_async(dispatch_get_main_queue(), _done);
    }
    [_lock unlock];
}

- (void)want:(NSArray<NSString *> *)paths
{
    NSString *new_paths[LOADER_SLOTS] = {nil};
    int count = 0;
    for (NSString *path in paths) {
        bool repeated = false;
        for (int n = 0; n < count; n++)
            repeated |= [new_paths[n] isEqualToString:path];
        if (!repeated && count < LOADER_SLOTS)
            new_paths[count++] = [path copy];
    }

    [_lock lock];
    SivLoaded *results[LOADER_SLOTS] = {nil};
    uint64_t numbers[LOADER_SLOTS] = {0};
    for (int n = 0; n < count; n++) {
        int old = [self find:new_paths[n]];
        if (old >= 0) {
            results[n] = _results[old];
            _results[old] = nil;
            numbers[n] = _numbers[old];
        } else {
            numbers[n] = ++_last_number;
        }
    }
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (_results[n])
            [_trash addObject:_results[n]];
        _paths[n] = new_paths[n];
        _results[n] = results[n];
        _numbers[n] = numbers[n];
    }
    [_lock signal];
    [_lock unlock];
}

- (SivLoaded *)get:(NSString *)path
{
    [_lock lock];
    int n = [self find:path];
    SivLoaded *res = n >= 0 ? _results[n] : nil;
    [_lock unlock];
    return res;
}

@end
