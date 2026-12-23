#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bytes.h"
#include "icc.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))

// Tags with less than 12 bytes don't count.
static const uint8_t *find_tag(const uint8_t *p, size_t size, const char *tag,
                               size_t *tag_size)
{
    uint32_t count = be32(p + 128);
    for (uint32_t n = 0; n < count && 132 + (n + 1ull) * 12 <= size; n++) {
        const uint8_t *e = p + 132 + (size_t)n * 12;
        uint32_t off = be32(e + 4), len = be32(e + 8);
        if (!memcmp(e, tag, 4) && len >= 12 && (uint64_t)off + len <= size) {
            *tag_size = len;
            return p + off;
        }
    }
    return NULL;
}

// Converts UTF-16 to UTF-8, up to a 0 or as much as fits.
static void copy_utf16(char *dst, size_t dst_size, const uint8_t *src,
                       size_t units)
{
    size_t pos = 0;
    for (size_t n = 0; n < units; n++) {
        uint32_t c = be16(src + n * 2);
        if (c >= 0xd800 && c < 0xe000) {
            uint32_t low = n + 1 < units ? be16(src + n * 2 + 2) : 0;
            if (c < 0xdc00 && low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                n++;
            } else {
                c = '?';
            }
        }
        int more = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        if (!c || pos + more + 1 >= dst_size)
            break;
        static const uint8_t first[4] = {0, 0xc0, 0xe0, 0xf0};
        dst[pos++] = (char)(first[more] | c >> (6 * more));
        while (more--)
            dst[pos++] = (char)(0x80 | (c >> (6 * more) & 63));
    }
    dst[pos] = 0;
}

static void parse_name(struct icc *icc, const uint8_t *t, size_t len)
{
    if (!memcmp(t, "desc", 4)) {
        size_t n = MIN(be32(t + 8), len - 12);
        n = MIN(n, sizeof(icc->name) - 1);
        memcpy(icc->name, t + 12, n);
        icc->name[n] = 0;
    } else if (!memcmp(t, "mluc", 4) && len >= 28 && be32(t + 8)) {
        // The first language.
        size_t size = be32(t + 20), off = be32(t + 24);
        if (off < len) {
            copy_utf16(icc->name, sizeof(icc->name), t + off,
                       MIN(size, len - off) / 2);
        }
    }
}

static void parse_curve(struct icc *icc, const uint8_t *t, size_t len)
{
    char *gamma = icc->gamma;
    size_t size = sizeof(icc->gamma);
    uint32_t count = be32(t + 8);
    if (!memcmp(t, "curv", 4)) {
        if (count == 0) {
            snprintf(gamma, size, "1 (linear)");
        } else if (count == 1 && len >= 14) {
            snprintf(gamma, size, "%.4g", be16(t + 12) / 256.0);
        } else if (count > 1 && len >= 12 + count * 2ull) {
            // Describe a table by the exponent at its middle.
            uint32_t middle = count / 2;
            double v = be16(t + 12 + (size_t)middle * 2) / 65535.0;
            double x = middle / (count - 1.0);
            if (v > 0 && v < 1 && x < 1) {
                snprintf(gamma, size, "about %.2f (table of %u)",
                         log(v) / log(x), (unsigned)count);
            } else {
                snprintf(gamma, size, "table of %u", (unsigned)count);
            }
        }
    } else if (!memcmp(t, "para", 4) && len >= 16) {
        double g = (int32_t)be32(t + 12) / 65536.0;
        snprintf(gamma, size, be16(t + 8) ? "%.4g with linear part" : "%.4g",
                 g);
    }
}

void icc_parse(struct icc *icc, const void *data, size_t size)
{
    const uint8_t *p = data;
    memset(icc, 0, sizeof(*icc));
    if (size < 132 || memcmp(p + 36, "acsp", 4))
        return;
    icc->valid = true;
    icc->major = p[8];
    icc->minor = p[9] >> 4;
    memcpy(icc->space, p + 16, 4);

    size_t len;
    const uint8_t *t = find_tag(p, size, "desc", &len);
    if (t)
        parse_name(icc, t, len);
    t = find_tag(p, size, "rTRC", &len);
    if (!t)
        t = find_tag(p, size, "kTRC", &len);
    if (t)
        parse_curve(icc, t, len);
}
