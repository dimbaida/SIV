# SIV

SIV (Simple Image Viewer) is a small, fast image viewer for looking at channels
and exact pixel values. There is only a Windows version so far; a Mac version
is planned.

    SIV.exe [image]

Opens PNG, JPG, BMP, GIF, TIFF, TGA, HDR and EXR.

## Keys

| Input | Action |
|---|---|
| `1` `2` `3` `4` | Show only red, green, blue or alpha |
| `` ` `` | Show RGB |
| `I` | Magnifier with pixel position and values |
| `H` | Histogram |
| `O` | File information |
| Wheel, `+`, `-` | Zoom |
| Middle mouse drag | Pan |
| `0` | Zoom to 100% |
| `F` | Fit the whole image to the window, enlarging small ones |
| `PageUp`, `PageDown` | Previous, next image in the folder |
| `Ctrl+O`, drag and drop | Open an image |
| `Q` | Quit |

## Pixel values

`0,0` is the top left pixel. The magnifier shows the values stored in the file:

- 8 and 16-bit images: the integer, and the same scaled to 0-1.
- Float images: the unclamped float, and the same as 0-255.

Float images are treated as linear and get the sRGB curve on screen only.
Color profiles are ignored, but `O` shows them.

The histogram covers the stored values from 0 to 1 and follows the channel keys.
Its height is scaled without the first and last bin, so that large black or
white areas don't hide the rest.

## Limits

- 16384 pixels per side.
- EXR: only the main color layer, cropped to the display window. No DWAA/DWAB
  compression and no deep images.
- GIF and multi-page TIFF: only the first frame.

## Building

Run `win\build.bat`. Needs Visual Studio with the "C++ Clang tools for Windows"
component. It creates `SIV.exe` in the repository root.

GitHub also builds and tests every pull request and every push to `main`. To
download `SIV.exe`, open a run on `main` and look under "Artifacts". Builds of
pull requests can contain unreviewed code. Downloads are deleted after 90 days.

Uses [stb_image](https://github.com/nothings/stb) and
[tinyexr](https://github.com/syoyo/tinyexr), see `third_party`.

## Development

- `core/`: code for both apps: pixel access, EXR/HDR/TGA decoding, histogram
  counting and zoom.
- `win/`: the Windows app.
- `mac/`: the Mac app, not started yet.
- `tests/`: tests with sample images. The expected results are in
  `tests/golden`.
- `third_party/`: libraries by other people, used by `core/` and the Windows app
  now, and by the Mac app later.

`tests/run.sh` tests `core/` on a Mac. On Windows, run `win\build.bat` and then
`tests\run.bat`, which tests `core/` and parts of the Windows app.

The rules for `core/`:

- `core/` is plain C11. It has no Windows or Apple headers and never calls the
  apps; the apps call it.
- The apps open files. `core/` gets bytes and returns pixels or text.
- Text in `core/` is UTF-8 `char`, not `wchar_t`, which is 2 bytes on Windows
  and 4 on a Mac. The Windows app converts at the border.
- The apps handle threads and the number of CPU cores. For example, `core/`
  counts one band of a histogram, and each app runs the bands on its own
  threads. The EXR decoder starts its own, as many as the app asks for.
- Code moves in small steps. Each step switches Windows to the shared version
  and deletes the old one, so there are never two copies.
- Every move to `core/` comes with a test that runs on both systems and compares
  exact pixel values.

Likely to move next: file info parsing. Window handling, rendering, text
drawing, file dialogs and the PNG/JPG/TIFF/GIF/BMP decoders stay native.

Daily work:

- `main` always builds. Features use short branches that are merged and deleted.
- A change to `core/` has to build on both systems before it is merged.
- The apps may get features at different times. Differences are listed in this
  README.
