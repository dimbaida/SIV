# Shared Core Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Move pixel access, EXR/HDR/TGA decoding, histogram counting and zoom from the Windows app to `core/`, with tests that run on Windows and Mac.

**Architecture:** The current Windows code first writes down what it returns for a set of sample files. After that, code moves one part at a time, and both systems must keep returning the same. The Windows app keeps opening files, running threads and decoding with WIC, and calls `core/` for the rest.

**Tech Stack:** C11, clang and clang-cl, tinyexr, stb_image, Python 3 for making samples, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-23-mac-app-design.md`, step 1 of "Order of work". The rules for `core/` are in `README.md`, section "Development".

## Global Constraints

- `core/` is plain C11 without Windows or Apple headers. It doesn't open files or start threads, and never calls the apps.
- Text in `core/` is UTF-8 `char`.
- When code moves, Windows switches to it and the old copy is deleted in the same commit.
- The Windows app behaves as before, including its error messages.
- `third_party/` isn't edited. The Mac builds tinyexr without `EXR_USE_LIBDEFLATE`.
- Code style is in `CLAUDE.md`. Own code compiles without warnings: `/W4` on Windows, `-Wall -Wextra` on the Mac.
- Mac builds use `-ffp-contract=off`, so that both systems round the same way.
- No Mac app code. That is the next step of the spec.
- Commit messages by Claude end with its `Co-Authored-By` line.

## Review Focus

1. A damaged or cut-off EXR, HDR or TGA: an error message, no crash. Pinned in Task 2.
2. An empty file, or one with the wrong extension: an error message. Pinned in Task 2.
3. Uppercase extensions, dots in folder names, names that aren't ASCII: recognized as before. Pinned in Task 2.
4. NaN and infinity in a float image: NaN isn't counted, infinity counts as above or below. Pinned in Task 3.
5. An image smaller than one histogram band, and one whose height is an exact multiple of a band: every row counted once. Pinned in Task 3.

## File Structure

| File | Contains |
|---|---|
| `core/image.c/.h` | `struct image`, allocation, size check, pixel access, orientation, format by extension |
| `core/decode.c/.h` | EXR, HDR and TGA from memory |
| `core/histogram.c/.h` | counting bands, merging |
| `core/view.c/.h` | zoom and position |
| `win/src/image_load.c/.h` | reading files, WIC, calling `core/`. What is left of `win/src/image.c` |
| `win/src/histogram_run.c/.h` | running the bands on the Windows thread pool |
| `win/src/utf8.c/.h` | text conversion |
| `tests/` | samples, expected results, test programs, `run.sh`, `run.bat` |

No two C files may have the same name, because their `.obj` files share `build\win`.

---

### Task 1: Record what the current code returns

**Files:**
- Create: `tests/make_samples.py`, `tests/make_exr.c`, `tests/samples/*`, `tests/dump.c`, `tests/load.h`, `tests/load_win.c`, `tests/run.bat`, `tests/golden/core.txt`, `tests/golden/histogram.txt`, `tests/golden/wic.txt`
- Modify: `.github/workflows/build.yml`, `.gitattributes`

**Interfaces:**
- Consumes: `image_load()` and `histogram_compute()` as they are now in `win/src`.
- Produces: `struct image *test_load(const char *path, char *err, size_t err_len)` and `bool test_histogram(struct histogram *hist, const struct image *img)` in `tests/load.h`, implemented for the Windows code in `load_win.c`. `dump images|histogram FILE...` prints one line per file. `tests\run.bat` builds and runs everything on Windows, and ends with an error if a result differs.

- [ ] **Step 1: Make the samples**

Small files, all under 100 KB together, made by the two programs and committed. Pixels are asymmetric, so that a swapped channel, row or column changes the result.

| Files | Cover |
|---|---|
| `exr_none`, `_rle`, `_zips`, `_zip`, `_piz`, `_pxr24`, `_b44`, `_zstd` | each compression, half, RGBA, 37x21 |
| `exr_float`, `exr_uint`, `exr_mixed` | other pixel types; half and float together |
| `exr_noalpha`, `exr_y`, `exr_layer` | RGB only; only Y; channels `beauty.R` and so on |
| `exr_yc` | luminance and chroma: Y 0.5, RY and BY 0, subsampled. Not in the golden files, because its conversion may round differently |
| `exr_window` | data window partly outside of the display window |
| `exr_outside` | data window entirely outside |
| `exr_special` | NaN, both infinities, negative values, -0 |
| `exr_64`, `exr_65`, `exr_128` | heights around the band size of 64 |
| `tga_rgb`, `tga_rgba_rle`, `tga_gray`, `tga_bottomup` | TGA types and row order |
| `hdr_rgbe` | Radiance with several exponents |
| `bad_empty.exr`, `bad_text.exr`, `bad_text.hdr`, `bad_text.tga` | 0 bytes; plain text |
| `UPPER.EXR` | uppercase extension |
| `wic_rgba8.png`, `wic_rgba16.png`, `wic_gray16.png`, `wic_palette.png`, `wic_float.tif`, `wic_orient6.tif` | decoded by WIC, only for Windows |

`.gitattributes` gets `tests/samples/** -text` and `tests/golden/** text eol=lf`.

- [ ] **Step 2: Write `dump.c` and `load_win.c`**

Lines for `images`: `NAME WxH DEPTH HASH` or `NAME error: TEXT`. DEPTH is `u8`, `u16`, `f16` or `f32`, HASH is 64-bit FNV-1a over the pixel bytes in hex. Lines for `histogram`: `NAME`, then for each channel `min max below above` with `%.9g` and `%u`, then the FNV-1a hash of `bins`.

- [ ] **Step 3: Write `run.bat`**

It works from any folder like `win\build.bat`, needs `win\build.bat` to have run before, builds into `build\win\tests` with the same flags, links `build\win\exr.lib`, writes the results next to the program, and compares each with `fc` against `tests\golden`. It stops at the first difference with exit code 1 and shows it.

- [ ] **Step 4: Run it on GitHub without golden files**

Add a step to the `windows` job after the first build that runs `tests\run.bat`, and one with `if: always()` that uploads `build/win/tests/*.txt` as `test-results`. Commit, push the branch `mac-app`, open a draft pull request "Move shared code to core/".
Expected: the step fails because there are no golden files, and `test-results` has all three results.

- [ ] **Step 5: Check the results by hand and commit them as golden files**

Every sample is listed, only the `bad_` files have errors, sizes are right, all lossless RGBA half samples have the same hash, and `exr_window` has the size of the display window. Then copy them to `tests/golden/`, commit and push.
Expected: `windows` passes.

---

### Task 2: Pixel access and decoding

**Files:**
- Create: `core/image.c/.h`, `core/decode.c/.h`, `win/src/image_load.c/.h`, `win/src/utf8.c/.h`, `tests/load_core.c`, `tests/test_core.c`, `tests/run.sh`
- Delete: `win/src/image.c`, `win/src/image.h`
- Modify: `win/src/loader.c`, `win/src/loader.h`, `win/src/playlist.c`, `win/src/render.h`, `win/src/histogram.h`, `win/src/main.c`, `win/build.bat`, `tests/load_win.c`, `tests/run.bat`, `.github/workflows/build.yml`

**Interfaces:**
- Consumes: `dump`, the golden files and `test_load()` from Task 1.
- Produces:

```c
// core/image.h: IMAGE_MAX_SIZE, enum image_depth and struct image as before
enum image_format { FORMAT_NONE, FORMAT_SYSTEM, FORMAT_EXR, FORMAT_HDR, FORMAT_TGA };
enum image_format image_format(const char *path); // by extension, any case
struct image *image_alloc(int w, int h, enum image_depth depth);
void image_free(struct image *img);
size_t image_pixel_size(const struct image *img);
bool image_is_float(const struct image *img);
void image_get_pixel(const struct image *img, int x, int y, int i[4], float f[4]);
bool image_check_size(int64_t w, int64_t h, char *err, size_t err_len);
struct image *image_orient(struct image *img, int orientation); // consumes img

// core/decode.h, for FORMAT_EXR, FORMAT_HDR and FORMAT_TGA
struct image *decode_image(enum image_format format, const void *data,
                           size_t size, int threads, char *err, size_t err_len);

// win/src/image_load.h
struct image *image_load(const wchar_t *path, wchar_t *err, size_t err_len);

// win/src/utf8.h
char *utf8_from_wide(const wchar_t *str); // free() it, NULL if out of memory
void utf8_to_wide(const char *str, wchar_t *buf, size_t len); // always ends in 0
```

`FORMAT_SYSTEM` is PNG, JPG, JPEG, BMP, GIF, TIF and TIFF. `image_supported_ext()` is replaced by `image_format() != FORMAT_NONE`.

- [ ] **Step 1: Write `test_core.c`, `load_core.c` and `run.sh`**

`load_core.c` reads a file and calls `decode_image()`. `run.sh` builds tinyexr once into `build/mac/exr.a` with parallel compilers, builds the tests with `-fsanitize=address,undefined` into `build/mac/tests`, runs `dump images` on the samples without `wic_`, compares with `golden/core.txt`, then runs `test_core tests/samples`. Tests in `test_core.c`:

```c
CHECK(image_format("a/b.c/x.PNG") == FORMAT_SYSTEM);
CHECK(image_format("фото.exr") == FORMAT_EXR);
CHECK(image_format("a.exr/file") == FORMAT_NONE);
CHECK(image_format("exr") == FORMAT_NONE);
CHECK(image_format(".tga") == FORMAT_TGA);
// image_get_pixel(): {0, 128, 255, 1} as u8 gives i equal to it, f = i / 255.0f
// {0, 1, 32768, 65535} as u16 gives i equal to it, f = i / 65535.0f
// {NAN, -1, 0.5, 7} as f32 gives i = {0, 0, 128, 255} and f unchanged
// image_orient(): a 3x2 image with values 1-6, for 2 to 8, against tables
CHECK(!image_check_size(0, 5, err, sizeof(err)) && !strcmp(err, "image is empty"));
CHECK(!image_check_size(16385, 1, err, sizeof(err)) &&
      !strcmp(err, "16385x1 is too large, the limit is 16384x16384"));
// exr_yc: f32, R, G and B within 1e-5 of 0.5, alpha 1
// every exr_, hdr_ and tga_ sample cut off after 0, 1, 2, ... bytes: returns
// NULL with a message, or an image of the right size, and never crashes
// every byte of exr_zip, hdr_rgbe and tga_rgba_rle inverted, one at a time: the
// same, except that the size may differ
```

The damaged files are decoded with one thread each, and `run.sh` and `run.bat` spread the samples over several processes, so that everything runs in about a minute.

- [ ] **Step 2: Run it**

Run: `tests/run.sh`
Expected: FAIL, because `core/image.h` doesn't exist.

- [ ] **Step 3: Move the code**

Move, don't rewrite: `git mv win/src/image.c core/decode.c` keeps most of the history. EXR, stb_image and `convert_exr()` stay there, the functions of `core/image.h` go to `core/image.c`, and reading files, `set_win_error()` and everything with WIC go to `win/src/image_load.c`. Error texts keep their wording. `min` and `max` come from `windows.h` now, so `core/` needs its own.

If inverted bytes crash inside tinyexr or stb_image, don't edit `third_party/`: report it with the file, and leave that byte out with a comment.

- [ ] **Step 4: Switch Windows**

`image_load()` reads the file, and passes the number of processors as `threads`. `win\build.bat` compiles `core\*.c` too and gets `/Icore`. `playlist.c` converts each name with `utf8_from_wide()`. The histogram and zoom code stays as it is in this task. `run.bat` also builds and runs `test_core`.

- [ ] **Step 5: Run it on the Mac and on GitHub**

Add a job `mac` on `macos-26` that runs `tests/run.sh`.
Run: `tests/run.sh`, then push and `sleep 20; gh pr checks --watch`
Expected: both jobs pass, and no golden file has changed. A difference between the systems is a bug, not a reason to change a golden file.

- [ ] **Step 6: Commit**

```bash
git add core win tests .github
git commit -m "Move pixel access and EXR, HDR and TGA decoding to core/"
```

---

### Task 3: Histogram

**Files:**
- Create: `core/histogram.c/.h`, `win/src/histogram_run.c/.h`
- Delete: `win/src/histogram.c`, `win/src/histogram.h`
- Modify: `win/src/main.c`, `tests/load_win.c`, `tests/load_core.c`, `tests/test_core.c`, `tests/run.sh`, `tests/run.bat`

**Interfaces:**
- Consumes: `struct image` and `image_*` from Task 2.
- Produces:

```c
// core/histogram.h: HIST_BINS and struct histogram as before
// What one thread has counted. Parts can be merged in any order.
struct hist_part;
int hist_bands(const struct image *img);
struct hist_part *hist_part_create(const struct image *img); // NULL if out of memory
void hist_part_count(struct hist_part *part, const struct image *img, int band);
void hist_part_merge(struct hist_part *dst, const struct hist_part *src);
void hist_part_finish(const struct hist_part *part, const struct image *img,
                      struct histogram *hist);
void hist_part_free(struct hist_part *part);

// win/src/histogram_run.h
bool histogram_compute(struct histogram *hist, const struct image *img);
```

- [ ] **Step 1: Write the tests**

`test_histogram()` in `load_core.c` counts all bands with two parts, odd bands in one and even in the other, and merges them. `run.sh` compares `dump histogram` with `golden/histogram.txt`. In `test_core.c`:

```c
// heights 1, 63, 64, 65 and 128: bins, below and above of each channel add up
// to w * h, for u8, u16, f16 and f32
// f32 {NAN, INFINITY, -INFINITY, 0.5}: channel 0 counts nothing and has
// min > max, channel 1 has above == 1, channel 2 below == 1, channel 3 bin 128
```

- [ ] **Step 2: Run them**

Run: `tests/run.sh`
Expected: FAIL, because `core/histogram.h` doesn't exist.

- [ ] **Step 3: Move the code and switch Windows**

`add_value()`, `merge()` and the counting loops move unchanged. `histogram_run.c` keeps the thread pool: each thread creates a part, takes bands with `InterlockedIncrement()`, and merges under the lock.

- [ ] **Step 4: Run everything and commit**

Run: `tests/run.sh`, then `git commit -m "Move histogram counting to core/"`, push, `sleep 20; gh pr checks --watch`
Expected: both jobs pass, and no golden file has changed.

---

### Task 4: Zoom and position

**Files:**
- Create: `core/view.c/.h`
- Modify: `win/src/main.c`, `tests/test_core.c`

**Interfaces:**
- Produces:

```c
// core/view.h
#define ZOOM_STEPS 4 // per doubling
#define ZOOM_MIN (1 / 256.0)
#define ZOOM_MAX 256.0
enum fit { FIT_NONE, FIT_SHRINK, FIT_WINDOW };
// Where the image is in the window, in window pixels.
struct view {
    double zoom;
    double x, y; // top left corner of the image
    enum fit fit; // follow the window size
};
void view_fit(struct view *v, enum fit fit, int win_w, int win_h, int img_w, int img_h);
void view_set_zoom(struct view *v, double zoom, double x, double y); // x/y stays in place
void view_step(struct view *v, int steps, double x, double y);
void view_resize(struct view *v, int old_w, int old_h, int win_w, int win_h, int img_w, int img_h);
void view_pixel(const struct view *v, int x, int y, int *px, int *py); // image pixel at a window pixel
```

- [ ] **Step 1: Write the tests**

```c
// fit, window 800x600: image 1600x600 gives zoom 0.5, x 0, y 150
// image 400x300: FIT_SHRINK gives 1, 200, 150, and FIT_WINDOW gives 2, 0, 0
// view_set_zoom() from {1, 10, 20} to 2 at 110, 120 gives x -90, y -80, FIT_NONE
// view_step() from zoom 1: +1 gives exp2(0.25), +4 gives 2, -4 gives 0.5
// from 0.9: +1 gives 1, and -1 gives exp2(-0.25)
// from 256: +1 stays at 256. From 1 / 256.0: -1 stays there
// view_resize() with FIT_NONE from 800x600 to 1000x700 moves x by 100 and y by 50
// view_resize() with FIT_WINDOW does the same as view_fit()
// view_pixel() for {2, 10, 20}: 10, 20 gives 0, 0; 13, 20 gives 1, 0; 9, 20 gives -1, 0
```

From 0.9, one step in reaches 1: `log2(0.9) * 4` is -0.61, its floor is -1, and -1 + 1 is 0. One step out: the ceiling is 0, and 0 - 1 is -1.

- [ ] **Step 2: Run them**

Run: `tests/run.sh`
Expected: FAIL, because `core/view.h` doesn't exist.

- [ ] **Step 3: Move the code and switch Windows**

From `fit_image()`, `set_zoom()`, `zoom_image()`, `WM_SIZE` and `paint()` in `main.c`, with the same formulas. In `main.c`, `s.zoom`, `s.x`, `s.y` and `s.fit` become `s.view`. The checks for a missing image and the redraws stay in `main.c`. The image is still drawn at whole pixels, `(int)floor(x + 0.5)`, and `view_pixel()` uses the same rounding.

- [ ] **Step 4: Run everything and commit**

Run: `tests/run.sh`, then `git commit -m "Move zoom and position to core/"`, push, `sleep 20; gh pr checks --watch`
Expected: both jobs pass.

---

### Task 5: Documentation

**Files:**
- Modify: `README.md`, `CLAUDE.md`, `docs/superpowers/specs/2026-12-23-mac-app-design.md`

- [ ] **Step 1: Update the text**

- `README.md`, "Development": add `core/` and `tests/` to the folders, say how to run `tests/run.sh` and `tests\run.bat`, and remove what has moved from "Likely to move".
- `CLAUDE.md`: `core/` exists and what it has; the test commands instead of "There are no automated tests yet"; golden files are only changed when a result is meant to change.
- Spec: add the status line `Step 1 is built, not yet checked on a PC.`

- [ ] **Step 2: Commit, push and check**

Expected: both jobs pass.

---

### Task 6: Check on a PC and merge

- [ ] **Step 1: Check the whole change**

Run: `git diff --stat origin/main...HEAD -- third_party`, `grep -rnE 'windows\.h|wchar_t|#import' core`
Expected: no output from either.

- [ ] **Step 2: Dmytro checks `SIV-windows` from the pull request on a PC**

A PNG, a JPG photo from a phone, an EXR, an HDR and a TGA: pixel values, histogram and file information as before. Zoom with the wheel and keys, `F`, `0`, resizing the window, panning. Holding `PageDown` in a folder with many images. A file and a folder with Ukrainian names. A text file renamed to `.exr` shows an error.

- [ ] **Step 3: Mark step 1 as done in the spec, push, wait for the build**

- [ ] **Step 4: Merge with a merge commit, after Dmytro says so**

```bash
gh pr ready
gh pr merge --merge --delete-branch
```
