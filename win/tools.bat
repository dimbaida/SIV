@echo off
rem For build.bat and tests\run.bat: finds the compilers and sets their flags.
set CFLAGS=/nologo /O2 /MT /std:c11 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS

where /q clang-cl && where /q fxc && exit /b 0
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "VS="
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo Visual Studio with "C++ Clang tools for Windows" not found.
    exit /b 1
)
rem vcvars64 can pick an older toolset, but tinyexr needs threads.h from 14.38+.
set "TOOLS="
set /p TOOLS=<"%VS%\VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt"
if not defined TOOLS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=%TOOLS% >nul || exit /b 1
set "PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%"
