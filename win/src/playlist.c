#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shlwapi.h>

#include "image.h"
#include "playlist.h"
#include "utf8.h"

static int compare(const void *a, const void *b)
{
    return StrCmpLogicalW(*(wchar_t *const *)a, *(wchar_t *const *)b);
}

static bool is_supported(const wchar_t *name)
{
    char *str = utf8_from_wide(name);
    bool res = str && image_format(str) != FORMAT_NONE;
    free(str);
    return res;
}

static void add(struct playlist *pl, int *capacity, const wchar_t *dir,
                size_t dir_len, const wchar_t *name)
{
    if (pl->count == *capacity) {
        int n = max(*capacity * 2, 64);
        wchar_t **paths = realloc(pl->paths, n * sizeof(*paths));
        if (!paths)
            return;
        pl->paths = paths;
        *capacity = n;
    }
    size_t len = wcslen(name) + 1;
    wchar_t *path = malloc((dir_len + len) * sizeof(*path));
    if (!path)
        return;
    memcpy(path, dir, dir_len * sizeof(*path));
    memcpy(path + dir_len, name, len * sizeof(*path));
    pl->paths[pl->count++] = path;
}

void playlist_open(struct playlist *pl, const wchar_t *path)
{
    struct playlist res = {0};
    int capacity = 0;
    const wchar_t *file = PathFindFileNameW(path);
    size_t dir_len = file - path;
    bool found = false;

    wchar_t *pattern = malloc((dir_len + 2) * sizeof(*pattern));
    if (pattern) {
        memcpy(pattern, path, dir_len * sizeof(*pattern));
        wcscpy(pattern + dir_len, L"*");

        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &fd,
                                    FindExSearchNameMatch, NULL,
                                    FIND_FIRST_EX_LARGE_FETCH);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                bool same = !_wcsicmp(fd.cFileName, file);
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    (same || is_supported(fd.cFileName))) {
                    add(&res, &capacity, path, dir_len, fd.cFileName);
                    found |= same;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        free(pattern);
    }

    // Keep files that can't be listed, so that opening them shows an error.
    if (!found)
        add(&res, &capacity, path, dir_len, file);

    if (res.count)
        qsort(res.paths, res.count, sizeof(*res.paths), compare);
    for (int n = 0; n < res.count; n++) {
        if (!_wcsicmp(res.paths[n], path))
            res.pos = n;
    }

    // Last, because path can be one of the old entries.
    for (int n = 0; n < pl->count; n++)
        free(pl->paths[n]);
    free(pl->paths);
    *pl = res;
}

const wchar_t *playlist_peek(const struct playlist *pl, int offset)
{
    int n = pl->pos + offset;
    return n >= 0 && n < pl->count ? pl->paths[n] : NULL;
}
