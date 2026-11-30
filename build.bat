@echo off
setlocal
pushd "%~dp0"

echo Configuring LiveWallpaper...
if not exist "build\CMakeCache.txt" (
    where ninja >nul 2>nul
    if not errorlevel 1 (
        cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    ) else (
        cmake -S . -B build
    )
) else (
    cmake -S . -B build
)
if errorlevel 1 goto :failed

echo.
echo Building Release executable and Rust shader library...
cmake --build build --config Release --target LiveWallpaper
if errorlevel 1 goto :failed

set "BUILD_OUTPUT_DIR=build"
if not exist "build\LiveWallpaper.exe" if exist "build\Release\LiveWallpaper.exe" set "BUILD_OUTPUT_DIR=build\Release"

if not exist "%BUILD_OUTPUT_DIR%\LiveWallpaper.exe" (
    echo Build completed without producing LiveWallpaper.exe.
    goto :failed
)
if not exist "%BUILD_OUTPUT_DIR%\live_wallpaper_rust.dll" (
    echo Build completed without producing live_wallpaper_rust.dll.
    goto :failed
)

echo.
echo Build succeeded: %CD%\%BUILD_OUTPUT_DIR%\LiveWallpaper.exe
popd
exit /b 0

:failed
set "BUILD_EXIT_CODE=%ERRORLEVEL%"
if "%BUILD_EXIT_CODE%"=="0" set "BUILD_EXIT_CODE=1"
echo.
echo Build failed with exit code %BUILD_EXIT_CODE%.
popd
exit /b %BUILD_EXIT_CODE%
