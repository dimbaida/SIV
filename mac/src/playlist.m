#include <stdbool.h>
#include <sys/stat.h>

#include "image.h"
#include "playlist.h"

// Finds the name of path in its folder dir. Returns nil if it isn't listed.
static NSString *find_name(NSArray<NSString *> *names, NSString *dir,
                           NSString *path)
{
    NSString *file = path.lastPathComponent;
    if ([names containsObject:file])
        return file;

    // Whether case and Unicode form matter depends on the volume. If they
    // don't, both paths are the same file.
    struct stat want, st;
    if (lstat(path.fileSystemRepresentation, &want))
        return nil;
    for (NSString *name in names) {
        if ([name compare:file options:NSCaseInsensitiveSearch])
            continue;
        NSString *other = [dir stringByAppendingPathComponent:name];
        if (!lstat(other.fileSystemRepresentation, &st) &&
            st.st_dev == want.st_dev && st.st_ino == want.st_ino)
            return name;
    }
    return nil;
}

static bool is_listed(NSString *dir, NSString *name)
{
    if ([name hasPrefix:@"."])
        return false;
    NSString *path = [dir stringByAppendingPathComponent:name];
    const char *str = path.fileSystemRepresentation;
    struct stat st;
    // Asking about the file is slow, so last. Follows symbolic links.
    return image_format(str) != FORMAT_NONE && !stat(str, &st) &&
           S_ISREG(st.st_mode);
}

@implementation SivPlaylist {
    NSString *_dir;
    NSArray<NSString *> *_names;
}

- (int)count
{
    return (int)_names.count;
}

- (void)open:(NSString *)path
{
    @autoreleasepool {
        NSString *dir = path.stringByDeletingLastPathComponent;
        // nil if macOS doesn't let us list the folder.
        NSArray<NSString *> *all = [NSFileManager.defaultManager
            contentsOfDirectoryAtPath:dir
                                error:nil];
        NSString *opened = find_name(all, dir, path);
        NSMutableArray<NSString *> *names = [NSMutableArray array];
        for (NSString *name in all) {
            if (![name isEqualToString:opened] && is_listed(dir, name))
                [names addObject:name];
        }
        if (!opened)
            opened = path.lastPathComponent;
        [names addObject:opened];
        [names sortUsingSelector:@selector(localizedStandardCompare:)];

        _dir = dir;
        _names = names;
        self.pos = (int)[names indexOfObject:opened];
    }
}

- (NSString *)peek:(int)offset
{
    int n = self.pos + offset;
    if (n < 0 || n >= self.count)
        return nil;
    return [_dir stringByAppendingPathComponent:_names[n]];
}

@end
