#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "utf8.h"

char *utf8_from_wide(const wchar_t *str)
{
    int size = WideCharToMultiByte(CP_UTF8, 0, str, -1, NULL, 0, NULL, NULL);
    char *res = size ? malloc(size) : NULL;
    if (res && !WideCharToMultiByte(CP_UTF8, 0, str, -1, res, size, NULL,
                                    NULL)) {
        free(res);
        res = NULL;
    }
    return res;
}

void utf8_to_wide(const char *str, wchar_t *buf, size_t len)
{
    int size = (int)strlen(str), count = 0;
    // Without room, the function would return the size it needs.
    if (len < 2)
        size = 0;
    while (size > 0) {
        count = MultiByteToWideChar(CP_UTF8, 0, str, size, buf, (int)len - 1);
        if (count)
            break;
        // Too long. Try without the last character, which can be several bytes.
        do {
            size--;
        } while (size > 0 && (str[size] & 0xc0) == 0x80);
    }
    buf[count] = 0;
}
