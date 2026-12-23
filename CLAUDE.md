# SIV

Small, fast, native image viewer for checking channels and exact pixel values.
`README.md` has the features, keys and limits.

## Current state

- The Windows app (Win32, Direct3D 11, WIC) is in `win/`.
- The Mac app (Cocoa, Metal, ImageIO) is in `mac/`. It has the same features,
  and wasn't tried on macOS 14 or 15.
- `core/` has pixel access, EXR/HDR/TGA decoding, histogram counting, zoom, file
  information, and the text and layout of the magnifier and histogram.
- Windows with all but the file information was checked on a PC on 2026-12-23,
  but not since the code of the magnifier, histogram and file information moved
  to `core/`. GitHub tests their text and layout, but not how they look.
- Read `docs/superpowers/specs/2026-12-23-mac-app-design.md` before Mac work or
  moving code to `core/`.

Update this section when any of that changes.

## Building

- Windows: run `win\build.bat`. It needs Visual Studio with "C++ Clang tools for
  Windows", and creates `siv.exe` in the repository root.
- Mac: run `mac/build.sh`. It needs the Xcode command line tools, and creates
  `siv.app` in the repository root.
- tinyexr is only compiled once. Delete `build/` to redo it.
- Tests: `tests/run.sh` and `mac/tests/run.sh` on a Mac, `tests\run.bat` on
  Windows after `win\build.bat`. GitHub runs all of them for every pull request.
- If the address sanitizer doesn't work with the installed Xcode, the Mac test
  scripts use Guard Malloc instead, and only GitHub runs the sanitizer.
- Change `tests/golden` only when a result is meant to change, and verify the
  new values independently of the code under test.
- A Mac can build, run and test its own app and `core/`, but can't build or run
  the Windows app. Say that changes to it made on a Mac haven't been run.
- Source files that are built together share a folder for their object files.
  So no two in `core/` and `win/src`, or in `core/` and `mac/src`, may have the
  same name, also not as `.c` and `.m`.

## Rules

- The magnifier has to show the values stored in the file. Never let a decoder
  apply color profiles, premultiply alpha or change the bit depth unnoticed.
- One `main` branch for both systems, with short branches for features. No
  permanent `win` or `mac` branches.
- Both apps stay native: no Qt, SDL or other cross-platform UI toolkit.
- `core/` is plain C11 without Windows or Apple headers. The apps open files and
  manage threads, and `core/` works on the data they pass in, or reads it with
  their function in `struct source`. Its text is UTF-8.
- Never keep two copies of the same code. When something moves to `core/`,
  Windows switches to it in the same change.
- Don't edit `third_party/`.
- This repository is public: no passwords, tokens, or private paths and
  addresses.

## Code style

- C11, 4 spaces, at most 80 columns, `snake_case`.
- Functions have their opening brace on its own line, everything else on the
  same line, except after a condition that spans several lines.
- Comments are short and say why, not what.
- Only add a dependency if there is no reasonable way without it.
