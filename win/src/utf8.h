#pragma once

#include <stddef.h>
#include <wchar.h>

// Text in core/ is UTF-8.

// free() the result. Returns NULL if out of memory.
char *utf8_from_wide(const wchar_t *str);

// Text that is too long is cut off after a whole character. len must be at
// least 1, because buf always ends in 0.
void utf8_to_wide(const char *str, wchar_t *buf, size_t len);
