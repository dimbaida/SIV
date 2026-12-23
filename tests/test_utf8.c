// Tests of win/src/utf8.c.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utf8.h"

static int failed;

#define CHECK(cond) check(cond, #cond, __LINE__)

static void check(bool ok, const char *text, int line)
{
    if (!ok) {
        fprintf(stderr, "test_utf8.c:%d: %s\n", line, text);
        failed++;
    }
}

static bool from_wide(const wchar_t *str, const char *want)
{
    char *res = utf8_from_wide(str);
    bool same = res && !strcmp(res, want);
    free(res);
    return same;
}

// Also checks that nothing is written after the first len characters.
static bool to_wide(const char *str, size_t len, const wchar_t *want)
{
    wchar_t buf[32];
    wmemset(buf, L'#', 32);
    utf8_to_wide(str, buf, len);
    bool same = !wcscmp(buf, want);
    for (size_t n = len; n < 32; n++)
        same &= buf[n] == L'#';
    return same;
}

int main(void)
{
    CHECK(from_wide(L"", ""));
    CHECK(from_wide(L"C:\\a.exr", "C:\\a.exr"));
    // "їжак", and a smiley that needs two wchar_t.
    CHECK(from_wide(L"\u0457\u0436\u0430\u043a \U0001f600.exr",
                    "\xd1\x97\xd0\xb6\xd0\xb0\xd0\xba \xf0\x9f\x98\x80.exr"));
    // File names can have half of such a pair.
    CHECK(from_wide(L"a\xd83d.exr", "a\xef\xbf\xbd.exr"));

    CHECK(to_wide("", 32, L""));
    CHECK(to_wide("", 1, L""));
    CHECK(to_wide("abc", 32, L"abc"));
    CHECK(to_wide("abc", 4, L"abc"));
    CHECK(to_wide("abc", 3, L"ab"));
    CHECK(to_wide("abc", 2, L"a"));
    CHECK(to_wide("abc", 1, L""));

    const char *hedgehog = "\xd1\x97\xd0\xb6\xd0\xb0\xd0\xba";
    CHECK(to_wide(hedgehog, 5, L"\u0457\u0436\u0430\u043a"));
    CHECK(to_wide(hedgehog, 4, L"\u0457\u0436\u0430"));
    CHECK(to_wide(hedgehog, 2, L"\u0457"));

    // The smiley is never cut in half.
    const char *smiley = "a\xf0\x9f\x98\x80z";
    CHECK(to_wide(smiley, 5, L"a\U0001f600z"));
    CHECK(to_wide(smiley, 4, L"a\U0001f600"));
    CHECK(to_wide(smiley, 3, L"a"));
    CHECK(to_wide(smiley, 2, L"a"));
    CHECK(to_wide(smiley + 1, 2, L""));

    if (failed) {
        fprintf(stderr, "%d checks failed\n", failed);
        return 1;
    }
    printf("passed\n");
    return 0;
}
