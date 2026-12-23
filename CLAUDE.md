# SIV

Small, fast, native image viewer for checking channels and exact pixel values.
`README.md` has the features, keys and limits.

## Current state

- Only the Windows app exists (Win32, Direct3D 11, WIC), in `win/`. `mac/` has
  only a README.
- `core/` has pixel access, EXR/HDR/TGA decoding, histogram counting and zoom.
  The Windows app with it has not been checked on a PC yet.
- Read `docs/superpowers/specs/2026-12-23-mac-app-design.md` before Mac work or
  moving code to `core/`.

Update this section when any of that changes.

## Building

- Windows: run `win\build.bat`. It needs Visual Studio with "C++ Clang tools for
  Windows", and creates `SIV.exe` in the repository root.
- tinyexr is only compiled once. Delete `build/` to redo it.
- Tests: `tests/run.sh` on a Mac, `tests\run.bat` on Windows after
  `win\build.bat`. GitHub runs both for every pull request.
- Change `tests/golden` only when a result is meant to change, and verify the
  new values independently of the code under test.
- A Mac can test `core/`, but can't build or run the Windows app. Say that
  changes to it made on a Mac haven't been run.
- No two C files in `core/` and `win/src` may have the same name, because their
  object files share a folder.

## Rules

- The magnifier has to show the values stored in the file. Never let a decoder
  apply color profiles, premultiply alpha or change the bit depth unnoticed.
- One `main` branch for both systems, with short branches for features. No
  permanent `win` or `mac` branches.
- Both apps stay native: no Qt, SDL or other cross-platform UI toolkit.
- `core/` is plain C11 without Windows or Apple headers. The apps open files and
  manage threads, and `core/` works on the data they pass in. Its text is UTF-8.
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
