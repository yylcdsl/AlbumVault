@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if not defined QT_ROOT (
    echo [ERROR] QT_ROOT is not set.
    exit /b 1
)
if not defined FFMPEG_ROOT (
    echo [ERROR] FFMPEG_ROOT is not set.
    exit /b 1
)
if not exist "build\AlbumQt.exe" (
    echo [ERROR] build\AlbumQt.exe not found. Run build.bat first.
    exit /b 1
)

rem --qmldir is required; otherwise QML modules such as QtQuick.Dialogs are missing.
"%QT_ROOT%\bin\windeployqt.exe" --release --qmldir "src\ui\qml" "build\AlbumQt.exe"
if errorlevel 1 goto :fail

rem windeployqt may not find VCINSTALLDIR in a trimmed shell. Copy the runtime explicitly.
set "CRT="
if defined VCToolsRedistDir set "CRT=%VCToolsRedistDir%x64\Microsoft.VC143.CRT"
if not defined CRT (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    set "VSROOT="
    if exist "%VSWHERE%" for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%I"
    if defined VSROOT for /d %%D in ("%VSROOT%\VC\Redist\MSVC\*") do set "CRT=%%~fD\x64\Microsoft.VC143.CRT"
)
if defined CRT if exist "%CRT%\msvcp140.dll" (
    copy /y "%CRT%\*.dll" "build\" >nul
) else (
    echo WARNING: MSVC runtime not found. Install the VC++ Redistributable.
)

rem The custom video kernel needs these five FFmpeg DLLs.
if exist "%FFMPEG_ROOT%\bin\avformat-62.dll" (
    copy /y "%FFMPEG_ROOT%\bin\avformat-62.dll" "build\" >nul
    copy /y "%FFMPEG_ROOT%\bin\avcodec-62.dll" "build\" >nul
    copy /y "%FFMPEG_ROOT%\bin\avutil-60.dll" "build\" >nul
    copy /y "%FFMPEG_ROOT%\bin\swscale-9.dll" "build\" >nul
    copy /y "%FFMPEG_ROOT%\bin\swresample-6.dll" "build\" >nul
) else (
    echo WARNING: FFmpeg runtime DLLs not found. Video playback will not start.
)

echo DEPLOY OK
exit /b 0

:fail
echo DEPLOY FAILED
exit /b 1
