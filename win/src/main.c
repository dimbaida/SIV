#include <math.h>
#include <stdbool.h>
#include <stdlib.h>

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlwapi.h>

#include "cursor.h"
#include "histogram_run.h"
#include "image.h"
#include "info.h"
#include "loader.h"
#include "playlist.h"
#include "render.h"

#define WM_LOADED WM_APP

#define ZOOM_STEPS 4 // per doubling
#define ZOOM_MIN (1 / 256.0)
#define ZOOM_MAX 256.0

#define SCAN_GRAVE 0x29 // the key left of 1, whatever the layout

enum fit {
    FIT_NONE,
    FIT_SHRINK, // only if larger than the window
    FIT_WINDOW,
};

static struct {
    HWND hwnd;
    struct render *render;
    struct loader *loader;
    struct playlist list;
    int direction; // of the last page key, to preload that way first

    // The image on screen. Differs from the current playlist entry while that
    // is still loading.
    wchar_t *shown_path;
    const struct image *shown;
    const wchar_t *error; // why the current entry can't be shown
    bool loading;

    double zoom;
    double x, y; // top left corner of the image in the window
    enum fit fit; // follow the window size
    int channel; // 0: RGB, 1-4: only R, G, B or A

    bool show_hist;
    bool hist_valid; // hist is for the shown image
    struct histogram hist;

    bool show_info;
    wchar_t *info_path; // which file info is about
    wchar_t info[4096];

    bool magnifier;
    bool panning;
    bool mouse_inside;
    HCURSOR cursor;
    POINT mouse;
    int wheel; // fraction of a wheel step
} s;

static void redraw(void)
{
    InvalidateRect(s.hwnd, NULL, FALSE);
}

static SIZE window_size(void)
{
    RECT rc;
    GetClientRect(s.hwnd, &rc);
    return (SIZE){max(rc.right, 1), max(rc.bottom, 1)};
}

static void fit_image(enum fit fit)
{
    s.fit = fit;
    if (!s.shown)
        return;
    SIZE win = window_size();
    s.zoom = fmin((double)win.cx / s.shown->w, (double)win.cy / s.shown->h);
    if (fit == FIT_SHRINK)
        s.zoom = fmin(s.zoom, 1);
    s.x = (win.cx - s.shown->w * s.zoom) / 2;
    s.y = (win.cy - s.shown->h * s.zoom) / 2;
}

// The image stays in place at window position x/y.
static void set_zoom(double zoom, double x, double y)
{
    if (!s.shown)
        return;
    s.x = x - (x - s.x) * zoom / s.zoom;
    s.y = y - (y - s.y) * zoom / s.zoom;
    s.zoom = zoom;
    s.fit = FIT_NONE;
    redraw();
}

// Go to the next power of 2^(1/ZOOM_STEPS), which always includes 100%.
static void zoom_image(int steps, double x, double y)
{
    if (!s.shown || !steps)
        return;
    double level = log2(s.zoom) * ZOOM_STEPS;
    level = steps > 0 ? floor(level + 1e-6) : ceil(level - 1e-6);
    double zoom = exp2((level + steps) / ZOOM_STEPS);
    set_zoom(fmin(fmax(zoom, ZOOM_MIN), ZOOM_MAX), x, y);
}

static void zoom_center(int steps)
{
    SIZE win = window_size();
    zoom_image(steps, win.cx / 2.0, win.cy / 2.0);
}

static void update_wanted(void)
{
    int dir = s.direction < 0 ? -1 : 1;
    const wchar_t *paths[LOADER_SLOTS] = {
        playlist_peek(&s.list, 0),
        playlist_peek(&s.list, dir),
        playlist_peek(&s.list, -dir),
        s.shown_path,
    };
    loader_want(s.loader, paths);
}

static void set_shown(const wchar_t *path, const struct image *img)
{
    free(s.shown_path);
    s.shown_path = img ? _wcsdup(path) : NULL;
    s.shown = img;
    s.hist_valid = false;
}

// Show the current playlist entry if it's ready, otherwise wait for WM_LOADED.
static void update_shown(void)
{
    const wchar_t *path = playlist_peek(&s.list, 0);
    if (!path)
        return;

    const struct loaded *res = loader_get(s.loader, path);
    s.loading = !res;
    s.error = NULL;
    if (res && (!s.shown || s.shown != res->img)) {
        const struct image *img = res->img;
        s.error = img ? NULL : res->err;
        if (img && !render_set_image(s.render, img, res->tex)) {
            s.error = L"not enough video memory";
            img = NULL;
        }

        // Keep the position, to compare images of the same size.
        static int last_w, last_h;
        set_shown(path, img);
        if (img && (s.fit || img->w != last_w || img->h != last_h))
            fit_image(s.fit == FIT_WINDOW ? FIT_WINDOW : FIT_SHRINK);
        if (img) {
            last_w = img->w;
            last_h = img->h;
        }

        wchar_t title[512];
        _snwprintf_s(title, ARRAYSIZE(title), _TRUNCATE, L"%s - SIV",
                     PathFindFileNameW(path));
        SetWindowTextW(s.hwnd, title);
    }
    redraw();
}

static void open_path(const wchar_t *path)
{
    wchar_t full[32768];
    if (!GetFullPathNameW(path, ARRAYSIZE(full), full, NULL))
        return;

    // Forget everything, because files could have changed on disk.
    set_shown(NULL, NULL);
    free(s.info_path);
    s.info_path = NULL;
    loader_want(s.loader, (const wchar_t *[LOADER_SLOTS]){full});

    playlist_open(&s.list, full);
    s.direction = 1;
    update_wanted();
    if (s.render)
        update_shown();
}

static void open_dialog(void)
{
    wchar_t path[32768] = L"";
    OPENFILENAMEW ofn = {
        .lStructSize = sizeof(ofn),
        .hwndOwner = s.hwnd,
        .lpstrFilter = L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;"
                       L"*.tga;*.hdr;*.exr\0All files\0*.*\0",
        .lpstrFile = path,
        .nMaxFile = ARRAYSIZE(path),
        .Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY,
    };
    if (GetOpenFileNameW(&ofn))
        open_path(path);
}

static void go(int offset, bool repeated)
{
    // While the key is held, wait for each image instead of skipping it.
    if (!playlist_peek(&s.list, offset) || (repeated && s.loading))
        return;
    s.list.pos += offset;
    s.direction = offset;
    update_wanted();
    update_shown();
}

static void on_key(WPARAM key, LPARAM lparam)
{
    bool ctrl = GetKeyState(VK_CONTROL) < 0;
    bool repeated = lparam & (1 << 30);

    if (ctrl) {
        if (key == 'O')
            open_dialog();
        return;
    }
    if (((lparam >> 16) & 0xff) == SCAN_GRAVE) {
        s.channel = 0;
        redraw();
        return;
    }

    switch (key) {
    case '1': case '2': case '3': case '4':
        s.channel = (int)key - '0';
        redraw();
        break;
    case VK_NUMPAD1: case VK_NUMPAD2: case VK_NUMPAD3: case VK_NUMPAD4:
        s.channel = (int)key - VK_NUMPAD0;
        redraw();
        break;
    case 'I':
        if (!repeated)
            s.magnifier = !s.magnifier;
        redraw();
        break;
    case 'H':
        if (!repeated)
            s.show_hist = !s.show_hist;
        redraw();
        break;
    case 'O':
        if (!repeated)
            s.show_info = !s.show_info;
        redraw();
        break;
    case 'F':
        fit_image(FIT_WINDOW);
        redraw();
        break;
    case '0': case VK_NUMPAD0: {
        SIZE win = window_size();
        set_zoom(1, win.cx / 2.0, win.cy / 2.0);
        break;
    }
    case VK_OEM_PLUS: case VK_ADD:
        zoom_center(1);
        break;
    case VK_OEM_MINUS: case VK_SUBTRACT:
        zoom_center(-1);
        break;
    case 'Q':
        DestroyWindow(s.hwnd);
        break;
    case VK_PRIOR:
        go(-1, repeated);
        break;
    case VK_NEXT:
        go(1, repeated);
        break;
    }
}

static bool magnifier_visible(void)
{
    return s.magnifier && s.shown && s.mouse_inside && !s.panning;
}

// The magnifier comes with its own cursor.
static void update_cursor(void)
{
    if (s.mouse_inside)
        SetCursor(magnifier_visible() ? NULL : s.cursor);
}

static void on_mouse_move(int x, int y)
{
    if (!s.mouse_inside) {
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, s.hwnd, 0};
        TrackMouseEvent(&tme);
        s.mouse_inside = true;
    }
    if (s.panning) {
        s.x += x - s.mouse.x;
        s.y += y - s.mouse.y;
        s.fit = FIT_NONE;
    }
    s.mouse = (POINT){x, y};
    if (s.panning || s.magnifier)
        redraw();
}

static void format_label(wchar_t *buf, size_t len)
{
    static const wchar_t *const channels[] = {
        L"RGB", L"Red", L"Green", L"Blue", L"Alpha",
    };
    static const wchar_t *const depths[] = {
        [DEPTH_U8] = L"8-bit", [DEPTH_U16] = L"16-bit",
        [DEPTH_F16] = L"16-bit float", [DEPTH_F32] = L"32-bit float",
    };

    const wchar_t *path = playlist_peek(&s.list, 0);
    if (!path) {
        _snwprintf_s(buf, len, _TRUNCATE, L"Drop an image here\nor press "
                     L"Ctrl+O");
        return;
    }

    const wchar_t *name = PathFindFileNameW(path);
    int pos = s.list.pos + 1, count = s.list.count;
    if (s.error || s.loading) {
        _snwprintf_s(buf, len, _TRUNCATE, L"%s\n%s\n%d/%d", name,
                     s.error ? s.error : L"loading...", pos, count);
    } else if (s.shown) {
        _snwprintf_s(buf, len, _TRUNCATE, L"%s\n%dx%d %s\n%s\n%.*f%%\n%d/%d",
                     name, s.shown->w, s.shown->h, depths[s.shown->depth],
                     channels[s.channel], s.zoom < 1 ? 1 : 0, s.zoom * 100, pos,
                     count);
    }
}

static void format_values(wchar_t *buf, size_t len, int px, int py)
{
    int i[4];
    float f[4];
    wchar_t pos[32];
    // Pad everything, so that the size of the magnifier never changes.
    swprintf(pos, ARRAYSIZE(pos), L"X %d  Y %d", px, py);
    if (px < 0 || py < 0 || px >= s.shown->w || py >= s.shown->h) {
        _snwprintf_s(buf, len, _TRUNCATE, L"%-21s\nR\nG\nB\nA", pos);
        return;
    }
    image_get_pixel(s.shown, px, py, i, f);
    _snwprintf_s(buf, len, _TRUNCATE,
                 L"%-21s\nR %5d  %-12.6g\nG %5d  %-12.6g\nB %5d  %-12.6g\n"
                 L"A %5d  %-12.6g", pos, i[0], f[0], i[1], f[1], i[2], f[2],
                 i[3], f[3]);
}

static void format_histogram(wchar_t *buf, size_t len)
{
    double total = (double)s.shown->w * s.shown->h;
    int pos = _snwprintf_s(buf, len, _TRUNCATE, L"        min       max");
    if (image_is_float(s.shown)) {
        pos += _snwprintf_s(buf + pos, len - pos, _TRUNCATE,
                            L"      <0      >1");
    }
    for (int c = 0; c < 4; c++) {
        // Nothing but NaN.
        bool empty = s.hist.min[c] > s.hist.max[c];
        pos += _snwprintf_s(buf + pos, len - pos, _TRUNCATE,
                            L"\n%c %9.4g %9.4g", L"RGBA"[c],
                            empty ? NAN : s.hist.min[c],
                            empty ? NAN : s.hist.max[c]);
        if (image_is_float(s.shown)) {
            pos += _snwprintf_s(buf + pos, len - pos, _TRUNCATE,
                                L" %6.2f%% %6.2f%%",
                                s.hist.below[c] * 100 / total,
                                s.hist.above[c] * 100 / total);
        }
    }
}

// Both are only computed when needed, so they cost nothing while hidden.
static void update_panels(void)
{
    if (s.show_hist && s.shown && !s.hist_valid) {
        s.hist_valid = histogram_compute(&s.hist, s.shown);
        if (s.hist_valid)
            render_set_histogram(s.render, &s.hist);
    }
    const wchar_t *path = playlist_peek(&s.list, 0);
    if (s.show_info && path && (!s.info_path || wcscmp(s.info_path, path))) {
        info_read(path, s.info, ARRAYSIZE(s.info));
        free(s.info_path);
        s.info_path = _wcsdup(path);
    }
}

static void paint(void)
{
    wchar_t label[1024] = L"", values[256] = L"", hist[512] = L"";
    update_panels();
    struct frame f = {
        .show_image = s.shown,
        // Whole pixels, so that 100% is exact.
        .x = (int)floor(s.x + 0.5),
        .y = (int)floor(s.y + 0.5),
        .zoom = s.zoom,
        .channel = s.channel,
        .label = label,
        .info = s.show_info && s.info_path ? s.info : L"",
        .histogram = s.show_hist && s.shown && s.hist_valid,
        .hist_text = hist,
        .magnifier = magnifier_visible(),
        .cx = s.mouse.x,
        .cy = s.mouse.y,
        .values = values,
    };
    format_label(label, ARRAYSIZE(label));
    if (f.histogram)
        format_histogram(hist, ARRAYSIZE(hist));
    if (f.magnifier) {
        f.px = (int)floor((s.mouse.x + 0.5 - f.x) / s.zoom);
        f.py = (int)floor((s.mouse.y + 0.5 - f.y) / s.zoom);
        format_values(values, ARRAYSIZE(values), f.px, f.py);
    }

    update_cursor();
    render_draw(s.render, &f);
    if (!render_present(s.render)) {
        MessageBoxW(s.hwnd, L"The graphics device was reset. Please start "
                    L"SIV again.", L"SIV", MB_ICONERROR);
        ExitProcess(1);
    }
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    // Messages sent before everything is set up.
    if (!s.render && msg != WM_DESTROY)
        return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT:
        ValidateRect(hwnd, NULL);
        paint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE: {
        static int old_w, old_h;
        int w = LOWORD(lp), h = HIWORD(lp);
        if (wp == SIZE_MINIMIZED)
            return 0;
        render_resize(s.render, w, h);
        if (s.fit) {
            fit_image(s.fit);
        } else if (old_w) {
            s.x += (w - old_w) / 2.0;
            s.y += (h - old_h) / 2.0;
        }
        old_w = w;
        old_h = h;
        redraw();
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT *rc = (const RECT *)lp;
        render_set_dpi(s.render, LOWORD(wp));
        DestroyCursor(s.cursor);
        s.cursor = cursor_create(LOWORD(wp));
        SetWindowPos(hwnd, NULL, rc->left, rc->top, rc->right - rc->left,
                     rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_LOADED:
        if (s.loading) {
            update_shown();
            update_wanted(); // drops the previous image
        }
        return 0;
    case WM_KEYDOWN:
        on_key(wp, lp);
        return 0;
    case WM_MOUSEWHEEL: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        s.wheel += GET_WHEEL_DELTA_WPARAM(wp);
        int steps = s.wheel / WHEEL_DELTA;
        s.wheel -= steps * WHEEL_DELTA;
        zoom_image(steps, p.x + 0.5, p.y + 0.5);
        return 0;
    }
    case WM_MBUTTONDOWN:
        on_mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        s.panning = true;
        SetCapture(hwnd);
        redraw();
        return 0;
    case WM_MBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        s.panning = false;
        redraw();
        return 0;
    case WM_MOUSEMOVE:
        on_mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) != HTCLIENT)
            break;
        SetCursor(magnifier_visible() ? NULL : s.cursor);
        return TRUE;
    case WM_MOUSELEAVE:
        s.mouse_inside = false;
        redraw();
        return 0;
    case WM_DROPFILES: {
        wchar_t path[32768];
        if (DragQueryFileW((HDROP)wp, 0, path, ARRAYSIZE(path)))
            open_path(path);
        DragFinish((HDROP)wp);
        SetForegroundWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, wchar_t *cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc = {
        .cbSize = sizeof(wc),
        .lpfnWndProc = wndproc,
        .hInstance = inst,
        .hbrBackground = GetStockObject(BLACK_BRUSH),
        .lpszClassName = L"SIV",
        .hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)), // from siv.rc
        .hIconSm = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                              GetSystemMetrics(SM_CXSMICON),
                              GetSystemMetrics(SM_CYSMICON), 0),
    };
    RegisterClassExW(&wc);
    int dpi = GetDpiForSystem();
    s.hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, L"SIV", L"SIV",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             1280 * dpi / 96, 800 * dpi / 96, NULL, NULL, inst,
                             NULL);
    s.loader = s.hwnd ? loader_create(s.hwnd, WM_LOADED) : NULL;
    if (!s.loader)
        return 1;
    s.cursor = cursor_create(GetDpiForWindow(s.hwnd));
    s.zoom = 1;
    s.fit = FIT_SHRINK;

    // Decode while the window and Direct3D are still being set up.
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1)
        open_path(argv[1]);

    ShowWindow(s.hwnd, show);
    s.render = render_create(s.hwnd);
    if (!s.render) {
        MessageBoxW(s.hwnd, L"Direct3D 11 is not available.", L"SIV",
                    MB_ICONERROR);
        return 1;
    }
    loader_set_device(s.loader, render_device(s.render));
    update_shown();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    ExitProcess(0); // without waiting for the loader
}
