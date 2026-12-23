#include <stdint.h>

#include "cursor.h"

void cursor_rects(int dpi, RECT rects[CURSOR_RECTS])
{
    int half = ((2 * dpi / 96 - 1) | 1) / 2; // the width is always odd
    int start = 4 * dpi / 96, end = 10 * dpi / 96;

    rects[0] = (RECT){-half, -half, half + 1, half + 1};
    rects[1] = (RECT){-half, -end, half + 1, -start + 1};
    rects[2] = (RECT){-half, start, half + 1, end + 1};
    rects[3] = (RECT){-end, -half, -start + 1, half + 1};
    rects[4] = (RECT){start, -half, end + 1, half + 1};
}

static void fill(uint32_t *bits, int size, RECT rc, uint32_t color)
{
    int center = size / 2;
    for (int y = rc.top + center; y < rc.bottom + center; y++) {
        for (int x = rc.left + center; x < rc.right + center; x++)
            bits[y * size + x] = color;
    }
}

HCURSOR cursor_create(int dpi)
{
    RECT rects[CURSOR_RECTS];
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
            RECT outline = rects[n];
            InflateRect(&outline, 1, 1);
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
