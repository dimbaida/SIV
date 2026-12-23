#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exr.h"

#include "bytes.h"
#include "describe.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

#define MAX_EXR_ATTRS 16
// In characters, not in bytes.
#define MAX_NAME 63
#define MAX_VALUE 72
// Enough bytes of a text from a file to know that it is longer than MAX_VALUE.
#define MAX_TEXT 400
// The search in a PNG or JPG reads at most this many blocks. Real files have a
// few hundred chunks or segments before the pixels at most, and need up to two
// blocks for each. Damaged ones could have millions, or gigabytes of nothing.
#define MAX_BLOCKS 4096
#define BLOCK_SIZE 4096

// --- Text

struct info {
    char *buf;
    size_t len, pos; // there is always room for the 0 at pos
};

// The length of the character at str, or 0 if it isn't valid UTF-8.
static int decode_char(const char *str, uint32_t *c)
{
    static const uint32_t smallest[5] = {0, 0, 0x80, 0x800, 0x10000};
    const uint8_t *s = (const uint8_t *)str;
    int len = s[0] < 0x80 ? 1 : s[0] >> 5 == 6 ? 2 : s[0] >> 4 == 14 ? 3 :
              s[0] >> 3 == 30 ? 4 : 0;
    *c = len > 1 ? s[0] & (0x7f >> len) : s[0];
    // Also ends at the 0 after the text.
    for (int n = 1; n < len; n++) {
        if (s[n] >> 6 != 2)
            return 0;
        *c = *c << 6 | (s[n] & 63);
    }
    bool surrogate = *c >= 0xd800 && *c < 0xe000;
    return *c >= smallest[len] && *c <= 0x10ffff && !surrogate ? len : 0;
}

// Text from files can contain anything, but has to be valid and stay on one
// line. Changes str and returns its new length in characters, at most max.
static int clean(char *str, int max)
{
    char *out = str, *end = str, *cut = str;
    int count = 0, used = 0;
    for (const char *in = str; *in;) {
        uint32_t c;
        int len = decode_char(in, &c);
        // With all line breaks of Unicode.
        bool space = len && (c <= 32 || (c >= 0x7f && c < 0xa0) ||
                             c == 0x2028 || c == 0x2029);
        if (!len || space) {
            *out++ = space ? ' ' : '?';
        } else {
            memmove(out, in, len);
            out += len;
        }
        in += MAX(len, 1);
        count++;
        if (!space) {
            end = out;
            used = count;
        }
        if (count == max - 3)
            cut = out;
    }
    *end = 0;
    if (used <= max)
        return used;
    memcpy(cut, "...", 4);
    return max;
}

__attribute__((format(printf, 3, 4)))
static void add(struct info *s, const char *name, const char *fmt, ...)
{
    char label[256], val[512], line[sizeof(label) + sizeof(val) + 16];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(val, sizeof(val), fmt, ap);
    va_end(ap);
    if (!clean(val, MAX_VALUE))
        return;
    snprintf(label, sizeof(label), "%s", name);
    // printf() would count bytes.
    int pad = MAX(13 - clean(label, MAX_NAME), 0);
    snprintf(line, sizeof(line), "%s%s%*s %s", s->pos ? "\n" : "", label, pad,
             "", val);

    char *dst = s->buf + s->pos;
    describe_copy(dst, s->len - s->pos, line);
    size_t size = strlen(dst);
    s->pos += size;
    // Nothing may follow, even if it is short enough.
    if (line[size])
        s->len = s->pos + 1;
}

// For numbers that a file can set to anything: printf() writes NaN and
// infinity differently on each system.
struct number {
    char str[32];
};

static struct number number(double v, int digits)
{
    struct number n;
    if (isnan(v))
        snprintf(n.str, sizeof(n.str), "nan");
    else if (isinf(v))
        snprintf(n.str, sizeof(n.str), v < 0 ? "-inf" : "inf");
    else
        snprintf(n.str, sizeof(n.str), "%.*g", digits, v);
    return n;
}

#define NUM(v, digits) number(v, digits).str

static bool read_at(const struct source *src, uint64_t pos, void *dst,
                    size_t len)
{
    return pos <= src->size && len <= src->size - pos &&
           src->read(src->user, pos, dst, len);
}

static void add_date(struct info *s, const char *name, const struct date *d)
{
    if (d->year) {
        add(s, name, "%04d-%02d-%02d %02d:%02d:%02d", d->year, d->month,
            d->day, d->hour, d->minute, d->second);
    }
}

static void add_file(struct info *s, const struct source *src,
                     const struct date *modified)
{
    unsigned long long size = src->size;
    if (size < 1024) {
        add(s, "File size", "%llu bytes", size);
    } else {
        // Like Windows does it: three digits, cut off instead of rounded, and
        // the next unit from 1000 on.
        static const char units[] = "KMGTPE";
        static const int scales[] = {1, 10, 100};
        double v = size / 1024.0;
        int unit = 0;
        for (; v >= 1000; v /= 1024)
            unit++;
        int digits = v < 10 ? 2 : v < 100 ? 1 : 0;
        v = floor(v * scales[digits]) / scales[digits];
        add(s, "File size", "%.*f %cB (%llu bytes)", digits, v, units[unit],
            size);
    }
    add_date(s, "Modified", modified);
}

static void add_size(struct info *s, int64_t w, int64_t h)
{
    if (w < 1 || h < 1)
        return;
    int64_t a = w, b = h;
    while (b) {
        int64_t t = a % b;
        a = b;
        b = t;
    }
    char mp[32] = "", ratio[48] = "";
    double pixels = (double)w * h;
    if (pixels >= 10000)
        snprintf(mp, sizeof(mp), ", %.2f MP", pixels / 1e6);
    if (h / a <= 32) {
        snprintf(ratio, sizeof(ratio), "%lld:%lld = ", (long long)(w / a),
                 (long long)(h / a));
    }
    add(s, "Resolution", "%lldx%lld%s, aspect %s%.4g", (long long)w,
        (long long)h, mp, ratio, (double)w / h);
}

// Reads small pieces one after the other, without a call to the app for each.
struct blocks {
    const struct source *src;
    uint64_t pos;
    size_t len;
    int count;
    uint8_t data[BLOCK_SIZE];
};

// len bytes at pos, valid until the next call. NULL if they are behind the end
// of the file or can't be read, or if there were too many blocks.
static const uint8_t *peek(struct blocks *b, uint64_t pos, size_t len)
{
    if (pos >= b->pos && pos - b->pos <= b->len &&
        len <= b->len - (size_t)(pos - b->pos))
        return b->data + (pos - b->pos);
    uint64_t size = b->src->size;
    if (pos > size || len > size - pos || b->count == MAX_BLOCKS)
        return NULL;
    b->count++;
    b->pos = pos;
    b->len = (size_t)MIN(size - pos, BLOCK_SIZE);
    if (!read_at(b->src, pos, b->data, b->len)) {
        b->len = 0;
        return NULL;
    }
    return b->data;
}

// --- PNG

struct png {
    bool complete; // everything before the pixels was read
    bool valid, has_icc;
    uint8_t ihdr[13];
    uint32_t gamma;   // times 100000, 0 if missing
    int intent;       // of sRGB, -1 if missing
    uint8_t cicp[4];  // all 0 if missing
};

static void read_png(struct png *png, const struct source *src)
{
    struct blocks b = {.src = src};
    uint64_t pos = 8;
    const uint8_t *p = peek(&b, 0, 8);
    if (!p || memcmp(p, "\x89PNG\r\n\x1a\n", 8))
        return;
    while ((p = peek(&b, pos, 8))) {
        if (!memcmp(p + 4, "IDAT", 4) || !memcmp(p + 4, "IEND", 4)) {
            png->complete = true;
            return;
        }
        uint32_t len = be32(p);
        p = peek(&b, pos, 8 + MIN(len, sizeof(png->ihdr)));
        if (!p)
            return;
        const uint8_t *d = p + 8;
        if (!memcmp(p + 4, "IHDR", 4) && len == sizeof(png->ihdr)) {
            memcpy(png->ihdr, d, sizeof(png->ihdr));
            png->valid = true;
        } else if (!memcmp(p + 4, "gAMA", 4) && len == 4) {
            png->gamma = be32(d);
        } else if (!memcmp(p + 4, "sRGB", 4) && len == 1) {
            png->intent = d[0];
        } else if (!memcmp(p + 4, "iCCP", 4)) {
            png->has_icc = true;
        } else if (!memcmp(p + 4, "cICP", 4) && len == 4) {
            memcpy(png->cicp, d, 4);
        }
        pos += 12ull + len;
    }
}

static void add_png(struct info *s, const struct png *png)
{
    static const char *const types[7] = {
        "gray", NULL, "RGB", "palette", "gray + alpha", NULL, "RGBA",
    };
    int type = png->ihdr[9];
    const char *name = type < 7 && types[type] ? types[type] : "unknown";
    add(s, "Stored as", "%s, %d bits per %s%s", name, png->ihdr[8],
        type == 3 ? "index" : "channel", png->ihdr[12] ? ", interlaced" : "");
    add(s, "Compression", "Deflate");
}

static const char *cicp_primaries(int n)
{
    switch (n) {
    case 1: return "Rec.709";
    case 9: return "Rec.2020";
    case 11: return "DCI-P3";
    case 12: return "Display P3";
    default: return "unknown primaries";
    }
}

static const char *cicp_transfer(int n)
{
    switch (n) {
    case 1: case 6: case 14: case 15: return "Rec.709 curve";
    case 4: return "2.2";
    case 5: return "2.8";
    case 8: return "1 (linear)";
    case 13: return "sRGB curve (about 2.2)";
    case 16: return "PQ (HDR)";
    case 18: return "HLG (HDR)";
    default: return "unknown";
    }
}

// --- JPG

struct jpeg {
    bool complete;  // everything before the pixels was read
    bool has_icc;
    int marker;     // start of frame, 0 if there is no valid one
    int components;
    int hor, ver;   // sampling factors of the first component
    int chroma_hor, chroma_ver; // and of the second one
};

// data is what follows the length of the segment.
static void read_sof(struct jpeg *jpeg, int marker, const uint8_t *data,
                     size_t len)
{
    // Depth, height, width, number of components, and 3 bytes for each.
    uint8_t d[12] = {0};
    memcpy(d, data, MIN(len, sizeof(d)));
    if (!d[5] || len < 6 + 3u * d[5])
        return;
    jpeg->marker = marker;
    jpeg->components = d[5];
    jpeg->hor = d[7] >> 4;
    jpeg->ver = d[7] & 15;
    jpeg->chroma_hor = d[10] >> 4;
    jpeg->chroma_ver = d[10] & 15;
}

static void read_jpeg(struct jpeg *jpeg, const struct source *src)
{
    static const char icc[] = "ICC_PROFILE"; // the 0 is a part of it
    struct blocks b = {.src = src};
    uint64_t pos = 2;
    const uint8_t *p = peek(&b, 0, 2);
    if (!p || memcmp(p, "\xff\xd8", 2))
        return;
    while ((p = peek(&b, pos, 2))) {
        int marker = p[1];
        // Decoders skip fill bytes, and anything else between segments.
        if (p[0] != 0xff || marker == 0xff || marker == 0) {
            pos++;
            continue;
        }
        // Markers without a length.
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
            pos += 2;
            continue;
        }
        // The pixels or the end of the image.
        if (marker == 0xda || marker == 0xd9) {
            jpeg->complete = true;
            return;
        }
        p = peek(&b, pos, 4);
        uint32_t len = p ? be16(p + 2) : 0;
        if (len < 2)
            return;
        pos += 4;
        len -= 2;
        p = peek(&b, pos, MIN(len, 12));
        if (!p)
            return;
        // 0xc4, 0xc8 and 0xcc are something else.
        if (marker == 0xc0 || (marker > 0xc0 && marker < 0xd0 && marker % 4)) {
            if (!jpeg->marker)
                read_sof(jpeg, marker, p, len);
        } else if (marker == 0xe2 && len >= sizeof(icc)) {
            jpeg->has_icc |= !memcmp(p, icc, sizeof(icc));
        }
        pos += len;
    }
}

static void add_jpeg(struct info *s, const struct jpeg *jpeg)
{
    static const char *const kinds[4] = {
        "baseline", "extended", "progressive", "lossless",
    };
    if (!jpeg->marker)
        return;
    // How many pixels share one chroma value, 0 if not a whole number.
    int hor = jpeg->chroma_hor, ver = jpeg->chroma_ver;
    int x = hor && jpeg->hor % hor == 0 ? jpeg->hor / hor : 0;
    int y = ver && jpeg->ver % ver == 0 ? jpeg->ver / ver : 0;
    const char *sub = jpeg->components == 1 ? "gray" :
                      jpeg->components == 4 ? "4 components" :
                      x == 1 && y == 1 ? "chroma 4:4:4" :
                      x == 2 && y == 1 ? "chroma 4:2:2" :
                      x == 2 && y == 2 ? "chroma 4:2:0" :
                      x == 1 && y == 2 ? "chroma 4:4:0" :
                      x == 4 && y == 1 ? "chroma 4:1:1" : "subsampled chroma";
    add(s, "Compression", "JPEG, %s%s, %s", kinds[jpeg->marker & 3],
        jpeg->marker > 0xc8 ? ", arithmetic coding" : "", sub);
}

// --- Formats decoded by the system

static void add_tiff(struct info *s, const struct system_info *info)
{
    int comp = info->compression;
    const char *name = comp == 1 ? "none" :
                       comp == 2 || comp == 3 ? "CCITT Group 3" :
                       comp == 4 ? "CCITT Group 4" :
                       comp == 5 ? "LZW" :
                       comp == 6 || comp == 7 ? "JPEG" :
                       comp == 8 || comp == 32946 ? "Deflate" :
                       comp == 32773 ? "PackBits" :
                       comp == 50000 ? "ZSTD" : "unknown";
    if (comp) {
        add(s, "Compression", "%s%s", name,
            info->predictor ? " + predictor" : "");
    }

    static const char *const photos[] = {
        "gray, white is zero", "gray", "RGB", "palette", "mask", "CMYK",
        "YCbCr", NULL, "CIELab",
    };
    int photo = info->photometric;
    if (photo >= 0 && photo < (int)COUNT(photos) && photos[photo]) {
        add(s, "Layout", "%s%s%s", photos[photo],
            info->planar ? ", planar" : "", info->tiled ? ", tiled" : "");
    }
}

// may_have_icc is false if the file certainly has no profile. Decoders make one
// up from other values, for example from EXIF or gAMA.
static void add_color(struct info *s, const struct system_info *info,
                      const struct png *png, bool may_have_icc)
{
    const struct icc *icc = &info->icc;
    // The PNG chunks are in order of precedence.
    if (png->cicp[0]) {
        add(s, "Color space", "%s (cICP)", cicp_primaries(png->cicp[0]));
        add(s, "Gamma", "%s", cicp_transfer(png->cicp[1]));
    } else if (icc->valid && may_have_icc) {
        add(s, "Color space", "%s", icc->name[0] ? icc->name :
                                                   "unnamed profile");
        add(s, "Gamma", "%s", icc->gamma[0] ? icc->gamma :
                                              "defined by the profile");
        add(s, "ICC profile", "version %d.%d, %s", icc->major, icc->minor,
            icc->space);
    } else if (png->intent >= 0 || info->exif_space == 1) {
        add(s, "Color space", "sRGB");
        add(s, "Gamma", "sRGB curve (about 2.2)");
    } else if (info->exif_space == 2) {
        add(s, "Color space", "Adobe RGB (EXIF)");
        add(s, "Gamma", "2.2");
    } else {
        add(s, "Color space", "not specified, shown as %s",
            info->is_float ? "linear" : "sRGB");
        if (!png->gamma)
            add(s, "Gamma", "not specified");
    }
    if (png->gamma) {
        add(s, png->cicp[0] || png->has_icc || png->intent >= 0 ?
               "gAMA chunk" : "Gamma", "%.4g (stored as %.5g)",
            100000.0 / png->gamma, png->gamma / 100000.0);
    }
}

// Only the usual form. Cameras without a clock write zeros or spaces.
static bool parse_taken(const char *str, struct date *date)
{
    static const char form[] = "0000:00:00 00:00:00";
    int v[7] = {0}, field = 0;
    // With the 0 at the end.
    for (size_t n = 0; n < sizeof(form); n++) {
        if (form[n] != '0') {
            if (str[n] != form[n])
                return false;
            field++;
        } else if (str[n] < '0' || str[n] > '9') {
            return false;
        } else {
            v[field] = v[field] * 10 + str[n] - '0';
        }
    }
    *date = (struct date){v[0], v[1], v[2], v[3], v[4], v[5]};
    return v[0] && v[1] >= 1 && v[1] <= 12 && v[2] >= 1 && v[2] <= 31 &&
           v[3] < 24 && v[4] < 60 && v[5] < 60;
}

static bool is_known(double v)
{
    return v > 0 && isfinite(v);
}

static void add_photo(struct info *s, const struct system_info *info)
{
    add(s, "Camera", "%s", info->camera);
    if (is_known(info->exposure) && info->exposure >= 1)
        add(s, "Exposure", "%.4g s", info->exposure);
    else if (is_known(info->exposure) && is_known(1 / info->exposure))
        add(s, "Exposure", "1/%.0f s", 1 / info->exposure);
    if (is_known(info->aperture))
        add(s, "Aperture", "f/%.3g", info->aperture);
    if (is_known(info->iso))
        add(s, "ISO", "%.0f", info->iso);
    if (is_known(info->focal))
        add(s, "Focal length", "%.4g mm", info->focal);
    struct date taken;
    if (parse_taken(info->taken, &taken))
        add_date(s, "Taken", &taken);
    add(s, "Software", "%s", info->software);
}

static void add_system(struct info *s, const struct system_info *info,
                       const struct source *src, const struct date *modified)
{
    bool is_png = !strcmp(info->format, "PNG");
    bool is_jpeg = !strcmp(info->format, "JPEG");
    struct png png = {.intent = -1};
    struct jpeg jpeg = {0};
    if (is_png)
        read_png(&png, src);
    if (is_jpeg)
        read_jpeg(&jpeg, src);

    add(s, "Format", "%s", info->format);
    add_file(s, src, modified);
    add_size(s, info->w, info->h);
    if (png.valid)
        add_png(s, &png);
    // What the decoder returns, for example "48bpp RGB".
    add(s, "Pixel format", "%s", info->pixel_format);
    if (is_jpeg)
        add_jpeg(s, &jpeg);
    if (!strcmp(info->format, "TIFF"))
        add_tiff(s, info);
    bool no_icc = (is_png && png.complete && !png.has_icc) ||
                  (is_jpeg && jpeg.complete && !jpeg.has_icc);
    add_color(s, info, &png, !no_icc);

    if (is_known(info->dpi_x) && is_known(info->dpi_y)) {
        add(s, "Density", "%.4gx%.4g DPI%s", info->dpi_x, info->dpi_y,
            info->dpi_unsure ? " (or not specified)" : "");
    }
    if (info->orientation > 1 && info->orientation <= 8)
        add(s, "Orientation", "EXIF %d (applied)", info->orientation);
    if (info->frames > 1)
        add(s, "Frames", "%d, showing the first", info->frames);
    add_photo(s, info);
}

// --- TGA

static void add_tga(struct info *s, const struct source *src)
{
    uint8_t h[18], footer[26], gamma[4];
    if (!read_at(src, 0, h, sizeof(h)))
        return;

    int type = h[2] & 7, bits = type == 1 ? h[7] : h[16];
    add_size(s, le16(h + 12), le16(h + 14));
    add(s, "Stored as", "%s, %d bits per pixel, %d of them alpha",
        type == 1 ? "palette" : type == 3 ? "gray" : "RGB", bits, h[17] & 15);
    add(s, "Compression", h[2] & 8 ? "RLE" : "none");
    add(s, "Row order", h[17] & 32 ? "top to bottom" : "bottom to top");
    add(s, "Color space", "not specified, shown as sRGB");

    // Version 2 files can have an extension area with a gamma value.
    bool has_gamma = false;
    if (src->size > sizeof(footer) &&
        read_at(src, src->size - sizeof(footer), footer, sizeof(footer)) &&
        !memcmp(footer + 8, "TRUEVISION-XFILE", 16))
    {
        uint32_t ext = le32(footer);
        has_gamma = ext && read_at(src, ext + 478ull, gamma, sizeof(gamma)) &&
                    le16(gamma + 2);
    }
    if (has_gamma)
        add(s, "Gamma", "%.4g", (double)le16(gamma) / le16(gamma + 2));
    else
        add(s, "Gamma", "not specified");
}

// --- HDR

// Reads "-Y 3" or the like. Returns the text after it, NULL if it is invalid.
static const char *parse_axis(const char *str, char *axis, int64_t *size)
{
    if ((str[0] != '-' && str[0] != '+') || (str[1] != 'X' && str[1] != 'Y') ||
        str[2] != ' ')
        return NULL;
    *axis = str[1];
    char *end;
    // Returns the largest number if it is too large.
    *size = strtoll(str + 3, &end, 10);
    return end > str + 3 && *size > 0 && *size <= INT_MAX ? end : NULL;
}

static void add_hdr_size(struct info *s, const char *line)
{
    char axis[2];
    int64_t size[2];
    line = parse_axis(line, &axis[0], &size[0]);
    if (!line)
        return;
    line += strspn(line, " ");
    if (parse_axis(line, &axis[1], &size[1]) && axis[0] != axis[1])
        add_size(s, size[axis[0] == 'Y'], size[axis[0] == 'X']);
}

static void add_hdr(struct info *s, const struct source *src)
{
    // Longer headers are cut off.
    char text[4096];
    size_t len = (size_t)MIN(src->size, sizeof(text) - 1);
    bool primaries = false, first = true;
    if (!read_at(src, 0, text, len))
        len = 0;
    text[len] = 0;

    for (char *line = text; line;) {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        if (!*line) {
            // The size is on the first line after the header.
            if (next)
                add_hdr_size(s, next);
            break;
        }
        char *value = strchr(line, '=');
        if (value && !first) {
            *value++ = 0;
            add(s, line, "%.*s", MAX_TEXT, value);
            primaries |= !strcmp(line, "PRIMARIES");
        }
        first = false;
        line = next;
    }
    add(s, "Stored as", "RGB with a shared exponent, 8 bits each");
    add(s, "Color space", primaries ? "linear, see PRIMARIES" :
                                      "linear, primaries not specified");
    add(s, "Gamma", "1 (linear)");
}

// --- EXR

static exr_result read_exr(void *user, uint64_t off, uint64_t len, void *dst)
{
    const struct source *src = user;
    return read_at(src, off, dst, (size_t)len) ? EXR_SUCCESS : EXR_ERROR_IO;
}

static void add_exr_primaries(struct info *s, const exr_header *hdr)
{
    static const struct {
        const char *name;
        float xy[8];
    } known[] = {
        {"Rec.709 / sRGB", {.64f, .33f, .3f, .6f, .15f, .06f, .3127f, .329f}},
        {"Rec.2020", {.708f, .292f, .17f, .797f, .131f, .046f, .3127f, .329f}},
        {"P3-D65", {.68f, .32f, .265f, .69f, .15f, .06f, .3127f, .329f}},
        {"ACEScg (AP1)", {.713f, .293f, .165f, .83f, .128f, .044f, .32168f,
                          .33767f}},
        {"ACES2065-1 (AP0)", {.7347f, .2653f, 0, 1, .0001f, -.077f, .32168f,
                              .33767f}},
    };
    if (!hdr->has_chromaticities) {
        add(s, "Color space", "linear, primaries not specified");
        return;
    }
    const float *c = hdr->chromaticities;
    for (size_t n = 0; n < COUNT(known); n++) {
        bool same = true;
        for (int i = 0; i < 8; i++)
            same &= fabsf(c[i] - known[n].xy[i]) < 0.002f;
        if (same) {
            add(s, "Color space", "linear, %s", known[n].name);
            return;
        }
    }
    add(s, "Color space", "linear, custom primaries");
    add(s, "Primaries", "R %s,%s G %s,%s B %s,%s W %s,%s", NUM(c[0], 4),
        NUM(c[1], 4), NUM(c[2], 4), NUM(c[3], 4), NUM(c[4], 4), NUM(c[5], 4),
        NUM(c[6], 4), NUM(c[7], 4));
}

// Appends to a list of names, as far as they fit.
static void append_name(char list[MAX_TEXT], const char *name)
{
    size_t len = strlen(list);
    snprintf(list + len, MAX_TEXT - len, "%s%s", len ? ", " : "", name);
}

static void add_exr_channels(struct info *s, const exr_header *hdr)
{
    static const char *const types[] = {"uint32", "half", "float"};
    char list[MAX_TEXT] = "";
    bool same = true;
    for (int n = 0; n < hdr->num_channels; n++) {
        const exr_channel *c = &hdr->channels[n];
        append_name(list, c->name);
        same &= c->pixel_type == hdr->channels[0].pixel_type;
    }
    if (hdr->num_channels) {
        add(s, "Depth", "%s%s", same ? "" : "mixed, first is ",
            types[hdr->channels[0].pixel_type % 3]);
    }
    add(s, "Channels", "%d: %s", hdr->num_channels, list);
}

// Returns false if the type isn't supported or the data doesn't fit to it.
static bool add_exr_attribute(struct info *s, const exr_attribute *a)
{
    if (!a->data || !a->size)
        return false;
    if (!strcmp(a->type_name, "string")) {
        add(s, a->name, "%.*s", (int)MIN(a->size, MAX_TEXT),
            (const char *)a->data);
        return true;
    }

    float f[3] = {0};
    int32_t i[2] = {0};
    memcpy(f, a->data, MIN(a->size, sizeof(f)));
    memcpy(i, a->data, MIN(a->size, sizeof(i)));
    if (!strcmp(a->type_name, "float") && a->size == 4)
        add(s, a->name, "%s", NUM(f[0], 6));
    else if (!strcmp(a->type_name, "int") && a->size == 4)
        add(s, a->name, "%d", i[0]);
    else if (!strcmp(a->type_name, "v2f") && a->size == 8)
        add(s, a->name, "%s, %s", NUM(f[0], 6), NUM(f[1], 6));
    else if (!strcmp(a->type_name, "v3f") && a->size == 12)
        add(s, a->name, "%s, %s, %s", NUM(f[0], 6), NUM(f[1], 6), NUM(f[2], 6));
    else if (!strcmp(a->type_name, "v2i") && a->size == 8)
        add(s, a->name, "%d, %d", i[0], i[1]);
    else if (!strcmp(a->type_name, "rational") && a->size == 8)
        add(s, a->name, "%d/%u", i[0], (unsigned)i[1]);
    else
        return false;
    return true;
}

static void add_exr_attributes(struct info *s, const exr_header *hdr)
{
    static const char *const skip[] = {
        "channels", "compression", "dataWindow", "displayWindow", "lineOrder",
        "pixelAspectRatio", "screenWindowCenter", "screenWindowWidth", "tiles",
        "type", "name", "chunkCount", "version", "chromaticities", "preview",
    };
    int shown = 0;
    for (int n = 0; n < exr_header_num_attributes(hdr); n++) {
        exr_attribute a;
        if (!EXR_OK(exr_header_get_attribute(hdr, n, &a)))
            continue;
        bool known = false;
        for (size_t i = 0; i < COUNT(skip); i++)
            known |= !strcmp(a.name, skip[i]);
        if (!known && add_exr_attribute(s, &a) && ++shown == MAX_EXR_ATTRS) {
            add(s, "...", "more attributes not shown");
            break;
        }
    }
}

static void add_exr(struct info *s, const struct source *src)
{
    static const char *const comps[] = {
        "none", "RLE", "ZIPS (zip, 1 line)", "ZIP (zip, 16 lines)", "PIZ",
        "PXR24 (lossy)", "B44 (lossy)", "B44A (lossy)", "DWAA (lossy)",
        "DWAB (lossy)", "HTJ2K256", "HTJ2K32", "ZSTD",
    };
    static const char *const orders[] = {
        "increasing Y", "decreasing Y", "random",
    };
    exr_reader *rd = NULL;
    exr_data_source data = {(void *)src, read_exr, src->size};
    exr_result r = exr_reader_open_source(&data, NULL, &rd);
    if (EXR_OK(r))
        r = exr_reader_parse_header(rd);
    if (!EXR_OK(r) || exr_reader_num_parts(rd) < 1) {
        add(s, "Error", "%s", exr_result_string(r));
        exr_reader_close(rd);
        return;
    }

    int parts = exr_reader_num_parts(rd);
    const exr_header *hdr = exr_reader_part_header(rd, 0);
    const exr_box2i *d = &hdr->data_window, *v = &hdr->display_window;
    add_size(s, (int64_t)v->max_x - v->min_x + 1,
             (int64_t)v->max_y - v->min_y + 1);
    add_exr_channels(s, hdr);
    add(s, "Compression", "%s", (unsigned)hdr->compression < COUNT(comps) ?
        comps[hdr->compression] : "unknown");
    add_exr_primaries(s, hdr);
    add(s, "Gamma", "1 (linear)");

    bool deep = hdr->part_type == EXR_PART_DEEP_SCANLINE ||
                hdr->part_type == EXR_PART_DEEP_TILED;
    if (hdr->tiled) {
        add(s, "Layout", "%s%ux%u tiles%s", deep ? "deep, " : "",
            (unsigned)hdr->tile_x_size, (unsigned)hdr->tile_y_size,
            hdr->level_mode == EXR_TILE_ONE_LEVEL ? "" : ", mipmapped");
    } else {
        add(s, "Layout", "%sscanlines, %s", deep ? "deep, " : "",
            orders[hdr->line_order % 3]);
    }
    add(s, "Data window", "%d,%d to %d,%d", d->min_x, d->min_y, d->max_x,
        d->max_y);
    add(s, "Display win.", "%d,%d to %d,%d", v->min_x, v->min_y, v->max_x,
        v->max_y);
    add(s, "Pixel aspect", "%s", NUM(hdr->pixel_aspect_ratio, 4));

    if (parts > 1) {
        char list[MAX_TEXT] = "";
        for (int n = 0; n < parts; n++)
            append_name(list, exr_reader_part_header(rd, n)->name);
        add(s, "Parts", "%d: %s", parts, list);
    }
    add_exr_attributes(s, hdr);
    exr_reader_close(rd);
}

// --- Interface

// Returns false if there is no room for anything.
static bool start(struct info *s, char *buf, size_t len)
{
    *s = (struct info){buf, len, 0};
    if (len)
        buf[0] = 0;
    return len > 0;
}

void describe_image(enum image_format format, const struct source *src,
                    const struct date *modified, char *buf, size_t len)
{
    struct info s;
    if (!start(&s, buf, len))
        return;
    add(&s, "Format", format == FORMAT_EXR ? "OpenEXR" :
                      format == FORMAT_HDR ? "Radiance HDR" : "TGA");
    add_file(&s, src, modified);
    if (format == FORMAT_EXR)
        add_exr(&s, src);
    else if (format == FORMAT_HDR)
        add_hdr(&s, src);
    else
        add_tga(&s, src);
}

void describe_system(const struct system_info *info, const struct source *src,
                     const struct date *modified, char *buf, size_t len)
{
    struct info s;
    if (!start(&s, buf, len))
        return;
    if (info) {
        add_system(&s, info, src, modified);
    } else {
        add(&s, "Format", "not recognized");
        add_file(&s, src, modified);
    }
}

void describe_error(const char *err, char *buf, size_t len)
{
    struct info s;
    if (start(&s, buf, len))
        add(&s, "Error", "%s", err);
}

void describe_copy(char *dst, size_t len, const char *src)
{
    size_t size = strlen(src);
    if (size >= len) {
        size = len - 1;
        while (size && (src[size] & 0xc0) == 0x80)
            size--;
    }
    memcpy(dst, src, size);
    dst[size] = 0;
}
