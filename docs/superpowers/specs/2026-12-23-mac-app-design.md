# SIV for Mac

Status: approved on 2026-12-23. Steps 1 and 2 are merged. Step 3 is written, but
the owner hasn't checked it on a Mac and a PC yet.

## Intent

The same viewer on a Mac: small, fast, and showing the exact values stored in
the file. It has the features and keys of the Windows app, and feels at home on
a Mac where the systems differ.

## Goals

- Everything in the README works: formats, channels, magnifier, histogram, file
  information, zoom, pan, going through a folder.
- The magnifier shows the stored values, proven by tests.
- Code that both apps need is in `core/`, and Windows uses it too.
- GitHub builds and tests both apps on every pull request.

## Not part of this

- New formats, such as HEIC or WebP, even though macOS could open them.
- HDR display. Float images get the sRGB curve on screen, like on Windows.
- The App Store, notarization and automatic updates.
- Intel Macs.

## Approaches

| | Approach | Trade-off |
|---|---|---|
| **A, proposed** | Objective-C for the Mac parts, C for `core/`, built by a shell script | Calls the C code directly and stays small. An older language |
| B | Swift with an Xcode project | More modern, but needs a bridge to the C code and a project file that is hard to review |
| C | One portable copy of the Windows code with `#ifdef` | Least new code, but against the rules of this repository |

## What was tested first

On an M1 Max with macOS 26, 2026-12-23:

- ImageIO returns the exact stored values for 16 small files made for this: PNG
  with 1 to 16 bits, palette, transparency and gamma, TIFF with integers, half
  and 32-bit float including negative values, and BMP. This works only when the
  decoded bytes are read directly. Drawing the image into a bitmap, the usual
  way, isn't safe, because it multiplies by alpha and converts colors.
- tinyexr works on Apple Silicon without libdeflate, whose ARM files are missing
  in `third_party/`. Values are equal to those from ffmpeg, bit for bit, for
  half and 32-bit float ZIP files. A 4K ZIP file loads in 50 ms.
- Metal can compile the shaders when the app starts, in about 0.1 s the first
  time. So building doesn't need Apple's separate Metal download.

## Parts

    core/                 C11, no system headers
      image.c/.h          pixel access, size limit, supported extensions
      decode.c/.h         EXR, HDR and TGA from memory
      histogram.c/.h      counting one band, merging
      view.c/.h           zoom steps, fitting, position
      describe.c/.h       text of the file information, EXR, HDR, TGA, PNG and
                          JPG headers
      chunks.c/.h         finding the chunks of a PNG and segments of a JPG
      icc.c/.h            reading a color profile
      panel.c/.h          text and layout of the magnifier and histogram, shape
                          of the cursor
      number.c/.h         numbers as text, the same on both systems
      bytes.h             big-endian and little-endian numbers
    tests/                one C program for core/, run on both systems
    mac/
      build.sh            creates siv.app in the repository root
      tools.sh            compiler flags and tinyexr, for all Mac scripts
      Info.plist
      src/
        main.m            app, menu, window, input
        render.m/.h       Metal
        shader.metal
        text.m/.h         Core Text into a texture
        image_load.m      reads a file and chooses the decoder
        decode_imageio.m  PNG, JPG, TIFF, GIF, BMP
        tiff_info.c/.h    what ImageIO doesn't tell about a TIFF
        info.m/.h         file information that ImageIO knows
        profile.c/.h      finding the color profile in a PNG, JPG or TIFF
        histogram_run.m   counting a histogram on all cores
        cursor.m/.h       the mouse cursor
        loader.m          background loading of the next and previous image
        playlist.m        images of the folder, in Finder's order
      tests/              exact pixels and file information, loading, drawing

## Behavior

Same as Windows unless listed here.

| | On a Mac |
|---|---|
| Open | `Cmd+O`, drag and drop on the window or the icon, "Open With" in Finder, or a path on the command line |
| Quit | `Q` or `Cmd+Q`. Closing the window quits as well |
| Zoom | Mouse wheel, `+`, `-`, pinch, or `Cmd` with a two-finger scroll |
| Pan | Middle mouse drag, or two-finger scroll |
| Next, previous | `PageDown` and `PageUp`, also the right and left arrow keys, because MacBooks have no page keys |
| Letter keys | Go by their position on the keyboard, so they also work with a Ukrainian layout |
| 100% | One image pixel is one physical pixel of the screen, also on Retina |
| Colors | The window is marked as sRGB, so macOS adapts it to the screen. The magnifier isn't affected |
| Cursor | The same white cross with a black edge as on Windows, over the image while the window is active. Otherwise the arrow |
| Magnifier | Only while the window is active, because macOS doesn't let an app in the background hide the cursor, so there would be two |
| File information | The color space is "unknown" if the file could have a profile that SIV can't read, for example in a GIF or BMP, because ImageIO makes up profiles. Pixel formats have other names, because those of Windows don't exist on a Mac. No density if the file has none |

## Decoding

- The bytes from ImageIO are rearranged to RGBA: gray is repeated, missing alpha
  is filled with 1, and byte order is fixed. No color profile is applied.
- Some values are calculated from the stored ones: palettes are looked up, gray
  is inverted if 0 is white, and less than 8 bits are scaled to 0-255.
- If all pixels of an 8-bit PNG are transparent, ImageIO loses their colors.
  Then stb_image decodes it.
- What ImageIO is known to read wrongly is an error, and so is any other format
  that it would open.
- TIFF files with premultiplied alpha show the values as stored.
- CMYK and Lab can't be shown as stored, because SIV shows RGB. They are
  converted, and the label says "converted to RGB".
- Images are turned upright according to their orientation tag, like on Windows.
- A cut-off or damaged PNG is an error. Other such files that ImageIO decodes
  can show wrong pixels, because it doesn't report them.
- JPG values can differ from Windows by a small rounding step, because each
  system has its own decoder. There is no single right answer for JPG.

## Order of work

Three pull requests. Each one leaves both systems working.

1. **Shared core.** Move pixel access, EXR/HDR/TGA, histogram counting and zoom
   to `core/`, and switch Windows to them. Add `tests/` and run it on Windows
   and Mac on GitHub. Dmytro checks Windows on a PC before merging.
2. **Usable Mac app.** Window, Metal, all formats, channels, zoom, pan, folder,
   the label, and the Mac build on GitHub.
3. **Panels.** Magnifier, histogram and file information. The parts of the file
   information that need no system decoder move to `core/`, so this also needs
   a Windows check on a PC. README and `CLAUDE.md` are updated.

Each gets a plan of its own.

## Checking the result

- `tests/` compares exact values on both systems: every channel layout and
  depth, EXR with each supported compression, damaged and cut-off files.
- `mac/tests/` repeats the 16 files above.
- The Mac app is run and looked at with real files on this Mac: Retina, each
  key, trackpad, and a large EXR.
- For the same PNG and EXR, the magnifier shows the same numbers on Windows and
  Mac.

## Risks

- **Step 1 changes working Windows code.** The tests are written first, and
  record what the current code returns.
- **Downloaded builds are blocked by macOS at first,** because they aren't
  notarized. That needs an Apple developer account for 99 USD a year. Building
  it yourself avoids this. The README explains how to open a downloaded one.
- **Access to folders.** macOS asks before an app may list Desktop, Documents or
  Downloads. If refused, SIV still opens the chosen image, but not the next one.

## Calls made here, easy to change

- macOS 14 or newer, on Apple Silicon only.
- `siv.app` is built with a script, like on Windows, without an Xcode project.
- tinyexr is built without libdeflate on the Mac, instead of adding files to
  `third_party/`.
