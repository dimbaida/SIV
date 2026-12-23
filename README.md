# SIV

SIV (Simple Image Viewer) is a small, fast image viewer for looking at channels
and exact pixel values.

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

Run `build.bat`. Needs Visual Studio with the "C++ Clang tools for Windows"
component.

Uses [stb_image](https://github.com/nothings/stb) and
[tinyexr](https://github.com/syoyo/tinyexr), see `third_party`.
