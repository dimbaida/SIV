#pragma once

#include <stddef.h>
#include <wchar.h>

// Describe an image file, one "name  value" line per property. Only reads the
// headers, so it's fast and also works on files that can't be decoded.
void info_read(const wchar_t *path, wchar_t *buf, size_t len);
