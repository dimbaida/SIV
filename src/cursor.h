#pragma once

#include <windows.h>

// White rectangles that make up a cross with a dot in the middle, relative to
// the pixel the cursor points at. Each needs a black outline of 1 pixel.
#define CURSOR_RECTS 5
void cursor_rects(int dpi, RECT rects[CURSOR_RECTS]);

// The same as a system cursor.
HCURSOR cursor_create(int dpi);
