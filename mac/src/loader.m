#include "image_load.h"
#include "loader.h"

size_t loader_upload_max = (size_t)512 << 20;

@implementation SivLoaded

- (instancetype)initWithImage:(struct image *)img
                      texture:(id)texture
                    converted:(bool)converted
                          err:(NSString *)err
{
    self = [super init];
    if (self) {
        _img = img;
        _texture = texture;
        _converted = converted;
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

// Call these two with the lock held.
- (int)find:(NSString *)path
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if ([_paths[n] isEqualToString:path])
            return n;
    }
    return -1;
}

- (NSString *)nextJob
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (_paths[n] && !_results[n])
            return _paths[n];
    }
    return nil;
}

// Waits for one thing to do and does it. Nothing may be held while waiting, or
// it couldn't be freed.
- (void)work
{
    NSString *path = nil;
    NSMutableArray<SivLoaded *> *trash = nil;

    [_lock lock];
    while (!_trash.count && !(path = [self nextJob]))
        [_lock wait];
    if (_trash.count) {
        trash = _trash;
        _trash = [[NSMutableArray alloc] init];
    }
    [_lock unlock];

    // Before loading more, so that there are never more than LOADER_SLOTS.
    if (trash)
        [trash removeAllObjects];
    else
        [self load:path];
}

- (void)load:(NSString *)path
{
    char err[256] = "";
    bool converted;
    struct image *img = image_load(path.fileSystemRepresentation, &converted,
                                   err, sizeof(err));

    // Can be dropped at any time while unlocked.
    [_lock lock];
    bool wanted = [self find:path] >= 0;
    [_lock unlock];

    id texture = nil;
    if (img && wanted &&
        (size_t)img->w * img->h * image_pixel_size(img) <= loader_upload_max)
        texture = _upload(img);
    SivLoaded *res = [[SivLoaded alloc]
        initWithImage:img
              texture:texture
            converted:converted
                  err:img ? nil : @(err)];

    [_lock lock];
    int n = [self find:path];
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
    for (int n = 0; n < count; n++) {
        int old = [self find:new_paths[n]];
        if (old >= 0) {
            results[n] = _results[old];
            _results[old] = nil;
        }
    }
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (_results[n])
            [_trash addObject:_results[n]];
        _paths[n] = new_paths[n];
        _results[n] = results[n];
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
