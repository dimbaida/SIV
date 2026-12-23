#include <stdint.h>

#include "cursor.h"
#include "panel.h"

static void fill(uint32_t *bits, int size, struct rect rc, uint32_t color)
{
    int center = size / 2;
    for (int y = rc.top + center; y < rc.bottom + center; y++) {
        for (int x = rc.left + center; x < rc.right + center; x++)
            bits[y * size + x] = color;
    }
}

HCURSOR cursor_create(int dpi)
{
    struct rect rects[CURSOR_RECTS];
    cursor_rects(dpi, rects);
    int size = (rects[4].right + 1) * 2 + 1;

    BITMAPINFO bi = {
        .bmiHeader = {
            .biSize = sizeof(bi.bmiHeader),
            .biWidth = size,
            .biHeight = -size,
            .biPlanes = 1,
            .biBitCount = 32,
        },
    };
    uint32_t *bits;
    HBITMAP color = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&bits,
                                     NULL, 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    HCURSOR cursor = NULL;
    if (color && mask) {
        for (int n = 0; n < CURSOR_RECTS; n++) {
            struct rect outline = {
                rects[n].left - 1, rects[n].top - 1,
                rects[n].right + 1, rects[n].bottom + 1,
            };
            fill(bits, size, outline, 0xff000000);
            fill(bits, size, rects[n], 0xffffffff);
        }
        ICONINFO info = {
            .xHotspot = size / 2,
            .yHotspot = size / 2,
            .hbmMask = mask,
            .hbmColor = color,
        };
        cursor = CreateIconIndirect(&info);
    }
    DeleteObject(color);
    DeleteObject(mask);
    return cursor ? cursor : LoadCursorW(NULL, IDC_CROSS);
}
