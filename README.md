# SIV

SIV (Simple Image Viewer) is a small, fast image viewer for looking at channels
and exact pixel values. There is a Windows version, and a Mac version for
macOS 14 or newer on Apple Silicon. The Mac version was only tested on macOS 26.

    siv.exe [image]                        Windows
    siv.app/Contents/MacOS/siv [image]     Mac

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

On the Mac:

- `Cmd+O` opens an image instead of `Ctrl+O`. You can also drop it on the window
  or the icon, or use "Open With" in Finder.
- `Cmd+Q` and closing the window quit too.
- The left and right arrow keys also go to the previous and next image.
- On a trackpad, two fingers pan. Pinch, or scroll with `Cmd`, to zoom. A mouse
  wheel zooms and middle mouse drag pans, like on Windows.
- Letter keys go by their position, so they work with any keyboard layout.
- The magnifier only appears while the window is active.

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

On the Mac:

- CMYK and Lab images are converted to RGB, and the label says so. With alpha
  they are refused.
- Some rare TIFFs are refused with an error, because macOS doesn't give their
  exact values: for example alpha in a separate plane, signed integers and 10
  bits per channel.
- TIFFs with more than one channel besides the colors are refused too. Only
  8-bit RGB with alpha first opens, without the other channels, and the label
  says so.
- An 8-bit RGB TIFF with alpha that is 0 in every pixel shows alpha as 255,
  unless the colors are premultiplied. The same goes for a fourth channel that
  isn't marked as alpha.
- Fully transparent pixels of a GIF are shown as 0, not in their stored color.
- BMP with 5 bits for each channel: values are up to 7 too low, for example
  white is 248. If the file has color masks for these 5 bits, it is refused, and
  so are most other masks, such as 10 bits per channel. Masks for 5, 6 and 5
  bits are right.
- A cut-off or damaged PNG is an error, except if a program saved too few pixels
  with a right checksum. A cut-off or damaged JPG, TIFF, GIF or BMP can show
  wrong pixels.
- `O` can't read color profiles in GIF and BMP files, so their color space is
  always "unknown".
- `O` has other names for pixel formats than on Windows, and no density if the
  file doesn't contain one.

## Building

- Windows: run `win\build.bat`. Needs Visual Studio with the "C++ Clang tools
  for Windows" component. It creates `siv.exe` in the repository root.
- Mac: run `mac/build.sh`. Needs the Xcode command line tools. It creates
  `siv.app` in the repository root.

GitHub also builds and tests every pull request and every push to `main`. To
download `siv.exe` or `siv.app` (in `siv-mac`), open a run on `main` and look
under "Artifacts". `siv-mac` is a zip inside of a zip, so unpack it twice.
Builds of pull requests can contain unreviewed code. Downloads are deleted after
90 days.

Uses [stb_image](https://github.com/nothings/stb) and
[tinyexr](https://github.com/syoyo/tinyexr), see `third_party`.

## Opening it on a Mac

A downloaded `siv.app` isn't notarized, so macOS blocks it at first. Open it
once, then go to System Settings > Privacy & Security and click "Open Anyway".

macOS may ask to let SIV access folders such as Desktop or Documents, because it
lists the other images in the folder. If you refuse, the image you chose still
opens, but not the next one.

## Development

- `core/`: code for both apps: pixel access, EXR/HDR/TGA decoding, zoom,
  histogram counting, file information, and the text and layout of the
  magnifier and histogram.
- `win/`: the Windows app.
- `mac/`: the Mac app, with its own tests in `mac/tests`.
- `tests/`: tests with sample images. The expected results are in
  `tests/golden`.
- `third_party/`: libraries by other people, used by `core/` and both apps.

On a Mac, `tests/run.sh` tests `core/` and `mac/tests/run.sh` tests the Mac app.
On Windows, run `win\build.bat` and then `tests\run.bat`, which tests `core/`
and parts of the Windows app.

The rules for `core/`:

- `core/` is plain C11. It has no Windows or Apple headers and never calls the
  apps; the apps call it. The one exception is `struct source`: file information
  can be anywhere in a file of several GB, so `core/` reads it with a function
  of the app.
- The apps open files. `core/` gets bytes and returns pixels or text.
- Text in `core/` is UTF-8 `char`, not `wchar_t`, which is 2 bytes on Windows
  and 4 on a Mac. The Windows app converts at the border.
- The apps handle threads and the number of CPU cores. For example, `core/`
  counts one band of a histogram, and each app runs the bands on its own
  threads. The EXR decoder starts its own, as many as the app asks for.
- Code moves in small steps. Each step switches Windows to the shared version
  and deletes the old one, so there are never two copies.
- Every move to `core/` comes with a test that runs on both systems and compares
  exact pixel values or text.

Window handling, rendering, text drawing, file dialogs and the
PNG/JPG/TIFF/GIF/BMP decoders stay native.

Daily work:

- `main` always builds. Features use short branches that are merged and deleted.
- A change to `core/` has to build on both systems before it is merged.
- The apps may get features at different times. Differences are listed in this
  README.
