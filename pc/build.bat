@echo off
setlocal EnableExtensions
cd /d "%~dp0"

rem Required environment variables:
rem   QT_ROOT      Qt 6.8 msvc2022_64 installation directory
rem   FFMPEG_ROOT  FFmpeg shared distribution root (include/ and lib/)
rem Optional: put CMake and Ninja on PATH.

if not defined QT_ROOT (
    echo [ERROR] QT_ROOT is not set. Example:
    echo         set "QT_ROOT=D:\Tools\Qt\6.8.3\msvc2022_64"
    exit /b 1
)
if not exist "%QT_ROOT%\lib\cmake\Qt6\Qt6Config.cmake" (
    echo [ERROR] Qt6Config.cmake not found under QT_ROOT: "%QT_ROOT%"
    exit /b 1
)
if not defined FFMPEG_ROOT (
    echo [ERROR] FFMPEG_ROOT is not set. Example:
    echo         set "FFMPEG_ROOT=D:\Tools\ffmpeg-shared"
    exit /b 1
)
if not exist "%FFMPEG_ROOT%\include\libavformat\avformat.h" (
    echo [ERROR] include\libavformat\avformat.h not found under FFMPEG_ROOT
    exit /b 1
)

rem Locate Visual Studio and load the MSVC + Windows SDK environment.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] vswhere.exe not found. Install Visual Studio 2022 C++ tools.
    exit /b 1
)
set "VSROOT="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT (
    echo [ERROR] No Visual Studio installation with MSVC x64 tools was found.
    exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :fail

where cmake >nul 2>nul
if errorlevel 1 (
    echo [ERROR] cmake not found on PATH. Install CMake or add Qt Tools\CMake_64\bin to PATH.
    exit /b 1
)
where ninja >nul 2>nul
if errorlevel 1 (
    echo [ERROR] ninja not found on PATH. Add Qt Tools\Ninja or standalone Ninja to PATH.
    exit /b 1
)

rem Pass clean as the first argument to remove the build directory first.
if /I "%~1"=="clean" if exist build rmdir /s /q build

cmake -G Ninja ^
 -DCMAKE_BUILD_TYPE=Release ^
 -DCMAKE_PREFIX_PATH="%QT_ROOT%" ^
 -DFFMPEG_ROOT="%FFMPEG_ROOT%" ^
 -B build -S .
if errorlevel 1 goto :fail

cmake --build build --parallel
if errorlevel 1 goto :fail

echo BUILD OK
exit /b 0

:fail
echo BUILD FAILED
exit /b 1
