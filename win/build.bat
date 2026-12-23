@echo off
rem Builds siv.exe. Needs Visual Studio with "C++ Clang tools for Windows".
setlocal
cd /d "%~dp0.."

call win\tools.bat || exit /b 1
set EXR=third_party\tinyexr
if not exist build\win\exr mkdir build\win\exr

rem Third-party code is only built once. Delete the build folder to redo it.
if exist build\win\exr.lib goto siv
echo Building tinyexr...
set EXRFLAGS=%CFLAGS% /c /w /DEXR_USE_THREADS /DEXR_USE_LIBDEFLATE /DEXR_ZLIB_DEFAULT_LIBDEFLATE=1 /I%EXR%\include /I%EXR%\src /I%EXR%\deps\math /I%EXR%\deps\zstd /I%EXR%\deps\libdeflate /Fobuild\win\exr\
rem The pipe makes this wait until all of the parallel compilers are done.
(
    start /b clang-cl %EXRFLAGS% %EXR%\deps\zstd\tinyexr_zstd.c
    start /b clang-cl %EXRFLAGS% %EXR%\deps\libdeflate\lib\*.c %EXR%\deps\libdeflate\lib\x86\*.c
    start /b clang-cl %EXRFLAGS% %EXR%\src\exr_jph*.c
    start /b clang-cl %EXRFLAGS% %EXR%\src\exr_a*.c %EXR%\src\exr_b*.c %EXR%\src\exr_c*.c %EXR%\src\exr_d*.c %EXR%\src\exr_f*.c %EXR%\src\exr_h*.c %EXR%\src\exr_l*.c %EXR%\src\exr_m*.c
    start /b clang-cl %EXRFLAGS% %EXR%\src\exr_p*.c %EXR%\src\exr_r*.c %EXR%\src\exr_s*.c %EXR%\src\exr_t*.c %EXR%\src\exr_u*.c %EXR%\src\exr_w*.c %EXR%\src\exr_z*.c
) 2>&1 | more
llvm-lib /nologo /out:build\win\exr.lib build\win\exr\*.obj || exit /b 1

:siv
fxc /nologo /O3 /T vs_4_0 /E vs_quad /Fh build\win\vs_quad.h win\src\shader.hlsl >nul || exit /b 1
for %%s in (ps_image ps_text ps_solid ps_histogram) do (
    fxc /nologo /O3 /T ps_4_0 /E %%s /Fh build\win\%%s.h win\src\shader.hlsl >nul || exit /b 1
)
rc /nologo /fo build\win\siv.res win\src\siv.rc || exit /b 1
clang-cl %CFLAGS% /W4 /Ibuild\win /Icore /Ithird_party /I%EXR%\include /Fobuild\win\ /Febuild\win\siv.exe ^
    win\src\*.c core\*.c build\win\siv.res build\win\exr.lib ^
    /link /subsystem:windows /opt:ref /opt:icf ^
    user32.lib gdi32.lib shell32.lib shlwapi.lib comdlg32.lib ole32.lib ^
    d3d11.lib dxgi.lib dxguid.lib windowscodecs.lib || exit /b 1
move /y build\win\siv.exe siv.exe >nul || exit /b 1
echo Built siv.exe
