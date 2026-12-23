#pragma once

#include <wchar.h>

// All supported images in one folder, in the order Explorer shows them.
struct playlist {
    wchar_t **paths;
    int count;
    int pos;
};

// Replace the contents with the folder of path, positioned at path.
void playlist_open(struct playlist *pl, const wchar_t *path);

// Returns NULL if there is no entry at this offset from the current one.
const wchar_t *playlist_peek(const struct playlist *pl, int offset);
