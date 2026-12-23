@echo off
rem Checks that the code still returns what is in tests\golden. Run
rem win\build.bat first. The results are in build\win\tests.
setlocal
cd /d "%~dp0.."

if not exist build\win\exr.lib (
    echo Run win\build.bat first.
    exit /b 1
)

rem The same as in win\build.bat.
where /q clang-cl && goto build
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "VS="
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo Visual Studio with "C++ Clang tools for Windows" not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%"

:build
set CFLAGS=/nologo /O2 /MT /std:c11 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS
set OUT=build\win\tests
if not exist %OUT% mkdir %OUT%
del /q %OUT%\*.txt 2>nul
clang-cl %CFLAGS% /W4 /Iwin\src /Ithird_party /Ithird_party\tinyexr\include /Fo%OUT%\ /Fe%OUT%\dump.exe ^
    tests\dump.c tests\load_win.c win\src\image.c win\src\histogram.c ^
    build\win\exr.lib shlwapi.lib ole32.lib windowscodecs.lib || exit /b 1

rem wic_ files are only decoded on Windows, so the Mac doesn't compare them.
rem The conversion of exr_yc may round differently on each system.
setlocal enabledelayedexpansion
set "CORE="
set "WIC="
for %%f in (tests\samples\*) do (
    set "NAME=%%~nf"
    if "!NAME:~0,4!"=="wic_" (
        set "WIC=!WIC! %%f"
    ) else if not "!NAME!"=="exr_yc" (
        set "CORE=!CORE! %%f"
    )
)
rem || also catches a crash, which has a negative exit code.
%OUT%\dump images %CORE% >%OUT%\core.txt || (
    echo dump images failed, core.txt ends at the file before.
    exit /b 1
)
%OUT%\dump histogram %CORE% >%OUT%\histogram.txt || (
    echo dump histogram failed, histogram.txt ends at the file before.
    exit /b 1
)
%OUT%\dump images %WIC% >%OUT%\wic.txt || (
    echo dump images failed, wic.txt ends at the file before.
    exit /b 1
)
%OUT%\dump histogram %WIC% >%OUT%\wic_histogram.txt || (
    echo dump histogram failed, wic_histogram.txt ends at the file before.
    exit /b 1
)

rem /b also sees differences in spaces and line endings, the other one shows
rem the lines.
for %%t in (core histogram wic wic_histogram) do (
    fc /b %OUT%\%%t.txt tests\golden\%%t.txt >nul 2>&1 || (
        echo %OUT%\%%t.txt is not the same as tests\golden\%%t.txt:
        fc /n %OUT%\%%t.txt tests\golden\%%t.txt
        exit /b 1
    )
)
echo All results are the same as in tests\golden.
