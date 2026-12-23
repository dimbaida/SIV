#pragma once

#include <stdbool.h>

#include <d3d11.h>
#include <windows.h>

#include "image.h"

// Current, next and previous image, plus the one still on screen while the
// current one loads.
#define LOADER_SLOTS 4

struct loaded {
    struct image *img;    // NULL if loading failed
    ID3D11Texture2D *tex; // copy of img without mipmaps, can be NULL
    wchar_t err[256];
};

struct loader;

// Decode images on a thread of their own. Sends msg to hwnd whenever one is
// finished. All functions must be called from the same thread.
struct loader *loader_create(HWND hwnd, UINT msg);

// Decoding starts right away, but nothing finishes before this is called.
void loader_set_device(struct loader *ld, ID3D11Device *dev);

// Set which files to keep in memory, most important first. Everything else is
// dropped. Paths can be NULL or repeated.
void loader_want(struct loader *ld, const wchar_t *const paths[LOADER_SLOTS]);

// Returns NULL if not finished yet. The result is valid for as long as the
// path is wanted.
const struct loaded *loader_get(struct loader *ld, const wchar_t *path);
