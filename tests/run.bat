@echo off
rem Checks that the code still returns what is in tests\golden. Run
rem win\build.bat first. The results are in build\win\tests.
setlocal
cd /d "%~dp0.."

if not exist build\win\exr.lib (
    echo Run win\build.bat first.
    exit /b 1
)

call win\tools.bat || exit /b 1
set OUT=build\win\tests
if not exist %OUT% mkdir %OUT%
del /q %OUT%\*.txt 2>nul
set FLAGS=%CFLAGS% /W4 /Icore /Iwin\src /Ithird_party /Ithird_party\tinyexr\include /Fo%OUT%\
clang-cl %FLAGS% /Fe%OUT%\dump.exe ^
    tests\dump.c tests\load_win.c core\*.c win\src\image_load.c ^
    win\src\utf8.c win\src\histogram_run.c win\src\info.c ^
    build\win\exr.lib ole32.lib windowscodecs.lib shlwapi.lib || exit /b 1
clang-cl %FLAGS% /Fe%OUT%\test_core.exe ^
    tests\test_core.c tests\load_core.c core\*.c build\win\exr.lib || exit /b 1
clang-cl %FLAGS% /Fe%OUT%\test_utf8.exe ^
    tests\test_utf8.c win\src\utf8.c || exit /b 1

rem wic_ files are only decoded on Windows, so the Mac doesn't compare them.
rem The conversion of exr_yc may round differently on each system, so only
rem test_core checks that one.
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

rem The information of all samples. info.txt has the files that the app reads
rem itself, info_wic.txt those that it gives to WIC.
set "INFO="
set "INFO_WIC="
for %%f in (tests\samples\* tests\info\*) do (
    set "OWN="
    for %%e in (.exr .hdr .tga) do if /i "%%~xf"=="%%e" set "OWN=1"
    if defined OWN (
        set "INFO=!INFO! %%f"
    ) else (
        set "INFO_WIC=!INFO_WIC! %%f"
    )
)
%OUT%\dump info %INFO% >%OUT%\info.txt || (
    echo dump info failed, info.txt ends at the file before.
    exit /b 1
)
%OUT%\dump info %INFO_WIC% >%OUT%\info_wic.txt || (
    echo dump info failed, info_wic.txt ends at the file before.
    exit /b 1
)

rem /b also sees differences in spaces and line endings, the other one shows
rem the lines.
for %%t in (core histogram wic wic_histogram info info_wic) do (
    fc /b %OUT%\%%t.txt tests\golden\%%t.txt >nul 2>&1 || (
        echo %OUT%\%%t.txt is not the same as tests\golden\%%t.txt:
        fc /n %OUT%\%%t.txt tests\golden\%%t.txt
        exit /b 1
    )
)
echo All results are the same as in tests\golden.

echo Testing core...
%OUT%\test_core tests\samples || exit /b 1
echo Testing utf8.c...
%OUT%\test_utf8 || exit /b 1

echo Testing damaged files...
rem One process for each sample. The pipe makes this wait until all of them are
rem done. Whether it passed is in the last line of each result. Parentheses
rem around the loop's body would be echoed for every sample.
(
    for %%f in (tests\samples\exr_* tests\samples\hdr_* tests\samples\tga_*) do ^
        @start /b %OUT%\test_core tests\samples %%~nxf >%OUT%\damaged_%%~nxf.txt
) 2>&1 | more
for %%f in (tests\samples\exr_* tests\samples\hdr_* tests\samples\tga_*) do (
    findstr /x /c:"passed" %OUT%\damaged_%%~nxf.txt >nul || (
        echo Damaged versions of %%~nxf failed, see the end of %OUT%\damaged_%%~nxf.txt.
        exit /b 1
    )
    for /f %%n in ('find /c ":" ^<%OUT%\damaged_%%~nxf.txt') do echo %%~nxf: %%n passed
)
