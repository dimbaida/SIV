# Splitting SIV into Windows and Mac development

Status: built, not yet checked on a PC. See docs/superpowers/plans/2026-12-23-win-mac-split.md.

## Intent

SIV is a Windows program today. Windows and Mac versions should be developed in
parallel in one repository, on one branch, in two folders, without either one
holding up or breaking the other.

## Goals

- `win/` and `mac/` sit side by side on `main`.
- Windows builds and behaves exactly as before the move.
- Every push shows whether Windows still builds, without needing a PC.
- There is an agreed place, with rules, for code that both apps use.

## Not part of this step

- Writing the Mac app. It gets a design of its own.
- Moving any code to `core/`. That starts with the Mac app.
- New features, or changes to the Windows C code.

## What must not happen

- Permanent `win` and `mac` branches.
- A cross-platform UI toolkit such as Qt or SDL. Both apps stay native.
- `#ifdef _WIN32` spread through shared code.

## Approaches

| | Approach | Trade-off |
|---|---|---|
| **A, picked** | Move Windows code to `win/`, then move shared parts to `core/` one at a time as the Mac app needs them | Some reusable code stays in `win/` for a while |
| B | Extract the whole core first | Cleanest result, but rewrites working Windows code before anything uses it |
| C | `win/` and `mac/` only, no sharing | Simplest, but every fix is made twice and pixel values can drift apart |

## Layout after this step

    SIV/
    ├── .github/workflows/build.yml
    ├── docs/
    ├── win/
    │   ├── build.bat
    │   └── src/            everything that is in src/ now
    ├── mac/
    │   └── README.md       says that the port hasn't started
    ├── third_party/        unchanged, used by both
    └── README.md

`core/` and `tests/` are added together with the first code that goes in them.

## Changes

1. **Move** `src/` to `win/src/` and `build.bat` to `win/build.bat` with
   `git mv`, in a commit with no content changes, so that history follows the
   files.
2. **Update `win/build.bat`** to work from the repository root, one level up:
   - sources come from `win\src`, output goes to `build\win`
   - `SIV.exe` still ends up in the repository root
   - it still works when double-clicked, and from any folder

   The old contents of `build/` are not used anymore, so the first build
   compiles tinyexr again.
3. **Automatic builds:** GitHub Actions runs `win\build.bat` on a Windows
   machine for every push to `main` and every pull request, and keeps `SIV.exe`
   as a download. The Mac build is added once there is something to build.
4. **README:** describe the layout, the rules below, and where to find the
   build script.

## Rules for shared code

These apply from the first file in `core/`, and go in the README now.

- `core/` is plain C11. No Windows or Apple headers, and it never calls the
  apps. The apps call it.
- Files are opened by the apps. `core/` gets bytes and returns pixels or text.
- Text in `core/` is UTF-8 `char`, not `wchar_t`, which is 2 bytes on Windows
  and 4 on a Mac. The Windows app converts at the border.
- Threads and the number of CPU cores are handled by the apps. For example,
  `core/` counts one band of a histogram, and each app runs the bands on its
  own thread pool.
- Code moves in small steps. Each step switches Windows to the shared version
  and deletes the old one, so there are never two copies.
- Every move to `core/` comes with a test that runs on both systems and compares
  exact pixel values.

Likely to move, in this order: pixel access, EXR/HDR/TGA decoding, histogram
counting, zoom and pan, file info parsing. Windows, rendering, text drawing,
file dialogs and the PNG/JPG/TIFF/GIF/BMP decoders stay native.

## Daily work

- `main` always builds. Features use short branches that are merged and deleted.
- A change to `core/` has to build on both systems before it is merged.
- The apps may get features at different times. The README lists differences.

## Checking the result

- The moved C files are identical to the ones before the move.
- The GitHub build succeeds and produces `SIV.exe`. This needs the repository to
  be on GitHub first.
- Dmytro runs that `SIV.exe` on a PC and opens a PNG and an EXR. A Mac can't
  check this part.

## Risks

- GitHub's Windows machine might not have the "C++ Clang tools" component. If
  so, the workflow installs it before building.
- The build script can't be run on a Mac, so mistakes in it only show up in the
  GitHub build. The move should not be called done before that has passed.

## Left to the builder

The exact workflow file, and the wording of both README files.
