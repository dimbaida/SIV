# Windows and Mac Split Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Move the Windows app to `win/`, make room for `mac/`, and build Windows on GitHub after every change.

**Architecture:** The GitHub build comes first and runs on the old layout, so that a failure after the move can only come from the move. Then the files move without changes, and only `build.bat` is adapted. All of it is one pull request.

**Tech Stack:** Windows batch, clang-cl, fxc and rc from Visual Studio, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-23-win-mac-split-design.md`

## Global Constraints

- No changes to the contents of any file in `src/` or `third_party/`.
- `SIV.exe` ends up in the repository root. Everything else that is built goes to `build\win`.
- `build.bat` works when double-clicked and from any folder.
- The move is a commit of its own, without content changes.
- No `core/` or `tests/` folder yet, and no Mac code.
- `build.bat` keeps CRLF line endings in the working copy (`.gitattributes` does this on checkout).
- Commit messages by Claude end with its `Co-Authored-By` line.

## Review Focus

1. The repository is in a folder with a space in its name: it still builds. Pinned in Task 1.
2. `build.bat` is started from another folder: it still builds the right files. Pinned in Task 1.
3. A second build, with tinyexr already compiled: it works and skips tinyexr. Pinned in Task 1.
4. An old `build\exr.lib` is left over from before the move: it is ignored. Pinned in Task 2.
5. The C code doesn't compile: the script fails, and the GitHub build turns red instead of offering an old `SIV.exe`. Pinned in Task 2.

---

### Task 1: Windows build on GitHub, old layout

**Files:**
- Create: `.github/workflows/build.yml`

**Interfaces:**
- Produces: workflow `Build` with job `windows`, artifact `SIV-windows`, branch `split-win-mac` with a draft pull request.

- [ ] **Step 1: Create the branch**

```bash
git switch -c split-win-mac
```

- [ ] **Step 2: Write the workflow**

The checkout folder has a space in it and the script is started from another folder on purpose. `windows-2025` has Visual Studio 2026 with the Clang component (checked 2026-12-23).

```yaml
name: Build

on:
  push:
    branches: [main]
  pull_request:

permissions:
  contents: read

jobs:
  windows:
    runs-on: windows-2025
    timeout-minutes: 20
    steps:
      - uses: actions/checkout@v7
        with:
          path: siv checkout
      - name: Build
        shell: cmd
        working-directory: ${{ runner.temp }}
        run: call "%GITHUB_WORKSPACE%\siv checkout\build.bat"
      - name: Build again, without tinyexr
        shell: cmd
        working-directory: ${{ runner.temp }}
        run: |
          call "%GITHUB_WORKSPACE%\siv checkout\build.bat" > log.txt || exit /b 1
          type log.txt
          findstr /c:"Building tinyexr" log.txt && exit /b 1
          exit /b 0
      - uses: actions/upload-artifact@v7
        with:
          name: SIV-windows
          path: siv checkout/SIV.exe
          if-no-files-found: error
```

- [ ] **Step 3: Commit, push and open a draft pull request**

```bash
git add .github/workflows/build.yml
git commit -m "Build the Windows app on GitHub"
git push -u origin split-win-mac
gh pr create --draft --title "Split into win/ and mac/" --body "Implements docs/superpowers/specs/2026-12-23-win-mac-split-design.md"
```

- [ ] **Step 4: Check the build**

Run: `sleep 20; gh pr checks --watch` (the check takes a moment to appear)
Expected: `windows` passes. If it fails, fix that before moving anything: this is the proof that the unchanged code builds there.

---

### Task 2: Move the Windows app to `win/`

**Files:**
- Move: `src/` to `win/src/`, `build.bat` to `win/build.bat`
- Modify: `win/build.bat`, `.github/workflows/build.yml`

**Interfaces:**
- Consumes: workflow `Build` and the pull request from Task 1.
- Produces: `win\build.bat`, which writes `SIV.exe` to the repository root and everything else to `build\win`.

- [ ] **Step 1: Move the files and commit nothing else**

```bash
mkdir win
git mv src win/src
git mv build.bat win/build.bat
git commit -m "Move the Windows app to win/"
```

- [ ] **Step 2: Check that nothing changed**

Run: `git show --find-renames --name-status --format= HEAD`
Expected: 20 lines, all starting with `R100`.

- [ ] **Step 3: Adapt `win/build.bat`**

| Now | New |
|---|---|
| `cd /d "%~dp0"` | `cd /d "%~dp0.."` |
| `build\exr`, `build\exr.lib`, `build\exr\*.obj` | `build\win\exr`, `build\win\exr.lib`, `build\win\exr\*.obj` |
| `/Fobuild\exr\` | `/Fobuild\win\exr\` |
| `/Fh build\vs_quad.h`, `/Fh build\%%s.h` | `/Fh build\win\vs_quad.h`, `/Fh build\win\%%s.h` |
| `src\shader.hlsl`, `src\siv.rc`, `src\*.c` | `win\src\shader.hlsl`, `win\src\siv.rc`, `win\src\*.c` |
| `build\siv.res` | `build\win\siv.res` |
| `/Ibuild`, `/Fobuild\`, `/Febuild\SIV.exe` | `/Ibuild\win`, `/Fobuild\win\`, `/Febuild\win\SIV.exe` |
| `move /y build\SIV.exe SIV.exe` | `move /y build\win\SIV.exe SIV.exe` |

`third_party` paths stay the same, because the script still runs from the repository root.

- [ ] **Step 4: Check for missed paths**

Run: `grep -nE '(^|[^n])\\src\\|[ :]src\\|build\\' win/build.bat | grep -vE 'build\\win|%EXR%'`
Expected: no output. Any line is a missed path.

- [ ] **Step 5: Update the workflow**

In both build steps, change `siv checkout\build.bat` to `siv checkout\win\build.bat`. Add this step before the first build, so that using the old library fails the build:

```yaml
      - name: Leave a broken library from before the move
        shell: cmd
        working-directory: siv checkout
        run: |
          mkdir build
          echo broken> build\exr.lib
```

Add this as the last step, after the upload:

```yaml
      - name: Code that doesn't compile has to fail
        shell: cmd
        working-directory: siv checkout
        run: |
          echo #error test> win\src\broken.c
          call win\build.bat && exit /b 1
          exit /b 0
```

- [ ] **Step 6: Commit, push and check**

```bash
git add win/build.bat .github/workflows/build.yml
git commit -m "Build the Windows app from win/"
git push
sleep 20; gh pr checks --watch
```

Expected: `windows` passes.

---

### Task 3: Mac folder and documentation

**Files:**
- Create: `mac/README.md`
- Modify: `README.md` (section "Building"), `CLAUDE.md` (sections "Current state" and "Building"), the status line of the spec

**Interfaces:**
- Consumes: the paths from Task 2.

- [ ] **Step 1: Create `mac/README.md`**

```markdown
# SIV for Mac

Not started yet. This will be a native app using Cocoa, Metal and ImageIO, with
a design of its own.

The rules for sharing code with the Windows app are in the
[main README](../README.md#development).
```

- [ ] **Step 2: Update `README.md`**

- Say near the top that only the Windows version exists, and a Mac version is planned.
- "Building": run `win\build.bat`. The Visual Studio requirement stays. Add that every push to `main` is built on GitHub, with `SIV.exe` under "Artifacts" of each run.
- New section `## Development` after "Building": the folders `win/`, `mac/` and `third_party/` with one line each, then every rule from "Rules for shared code" and "Daily work" in the spec. Say that `core/` is added with the first shared code.

- [ ] **Step 3: Update `CLAUDE.md`**

- "Current state": the Windows app is in `win/`, `mac/` is empty apart from a README, `core/` doesn't exist yet, and the split is done. Keep the line that the Mac app needs its own design.
- "Building": `build.bat` becomes `win\build.bat`. Add that GitHub builds Windows for every pull request, so changes made on a Mac can be built there, but still not run.

- [ ] **Step 4: Update the spec**

Change the status line to `Status: done, see docs/superpowers/plans/2026-12-23-win-mac-split.md.`

- [ ] **Step 5: Check for old paths**

Run: `git grep -nE '(^|[^/\\])(src/|build\.bat)' -- README.md CLAUDE.md mac`
Expected: no output, except for sentences that name `build.bat` without a path.

- [ ] **Step 6: Commit and push**

```bash
git add mac README.md CLAUDE.md docs
git commit -m "Document the win/ and mac/ layout"
git push
```

---

### Task 4: Check on a PC and merge

**Files:** none

- [ ] **Step 1: Check the whole change**

Run: `git diff --find-renames --name-status origin/main...HEAD`
Expected: `third_party/` isn't listed, and every file in `win/src/` is `R100`.

- [ ] **Step 2: Get the program**

Run: `gh run download --name SIV-windows --dir build/check "$(gh run list --branch split-win-mac --status success --limit 1 --json databaseId --jq '.[0].databaseId')"`
Expected: `file build/check/SIV.exe` says it is a PE32+ executable for x86-64.

- [ ] **Step 3: Dmytro checks it on a PC**

Open a PNG and an EXR. For each, press `I` and compare a pixel with the old `SIV.exe`, press `H` and `O`, and look at the icon in Explorer. If possible, double-click `win\build.bat` too.

- [ ] **Step 4: Mark the spec done**

Once the check has passed, change the status line of the spec to `Status: done, see docs/superpowers/plans/2026-12-23-win-mac-split.md.`, commit, push, and wait for the build to pass.

- [ ] **Step 5: Merge, after Dmytro says so**

A merge commit, not a squash: squashing would mix the move with the other changes and break the file history.

```bash
gh pr ready
gh pr merge --merge --delete-branch
```

- [ ] **Step 6: Check `main`**

Run: `git switch main && git pull && sleep 20 && gh run watch "$(gh run list --branch main --limit 1 --json databaseId --jq '.[0].databaseId')" --exit-status`
Expected: the build of `main` passes.
