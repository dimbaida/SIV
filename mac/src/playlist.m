#include <limits.h>
#include <stdbool.h>
#include <sys/attr.h>
#include <sys/stat.h>
#include <unistd.h>

#include "image.h"
#include "playlist.h"

// The name on disk, but exFAT can return the one in path. Returns nil if there
// is no such file.
static NSString *real_name(NSString *path)
{
    struct attrlist want = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = ATTR_CMN_NAME,
    };
    struct {
        uint32_t size;
        attrreference_t name;
        char text[1024];
    } res;
    char str[PATH_MAX];
    if (![path getFileSystemRepresentation:str maxLength:sizeof(str)] ||
        getattrlist(str, &want, &res, sizeof(res), FSOPT_NOFOLLOW))
        return nil;
    return @((char *)&res.name + res.name.attr_dataoffset);
}

static bool get_stat(NSString *path, struct stat *st)
{
    char str[PATH_MAX];
    return [path getFileSystemRepresentation:str maxLength:sizeof(str)] &&
           !lstat(str, st);
}

// Finds the name of path in its folder dir. Returns nil if it isn't listed.
static NSString *find_name(NSArray<NSString *> *names, NSString *dir,
                           NSString *path)
{
    NSString *file = path.lastPathComponent;
    if ([names containsObject:file])
        return file;
    // Which names are the same depends on the volume, so ask it.
    NSString *real = real_name(path);
    if (real && [names containsObject:real])
        return real;

    struct stat want, st;
    if (!get_stat(path, &want))
        return nil;
    for (NSString *name in names) {
        if (![name compare:file options:NSCaseInsensitiveSearch] &&
            get_stat([dir stringByAppendingPathComponent:name], &st) &&
            st.st_dev == want.st_dev && st.st_ino == want.st_ino)
            return name;
    }
    return nil;
}

static bool is_listed(NSString *dir, NSString *name)
{
    NSString *path = [dir stringByAppendingPathComponent:name];
    char str[PATH_MAX];
    struct stat st;
    // Asking about the file is slow, so last.
    if ([name hasPrefix:@"."] ||
        ![path getFileSystemRepresentation:str maxLength:sizeof(str)] ||
        image_format(str) == FORMAT_NONE || lstat(str, &st) ||
        (st.st_flags & UF_HIDDEN))
        return false;
    if (S_ISLNK(st.st_mode) && stat(str, &st))
        return false;
    return S_ISREG(st.st_mode);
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
    // nil if there is a NUL in the path. Loading "" shows an error.
    return [_dir stringByAppendingPathComponent:_names[n]] ?: @"";
}

@end
