@echo off
setlocal
set ROOT=%~dp0
set BIN=%ROOT%.toolchain\llvm-mingw-20261117-msvcrt-x86_64\bin

if not exist "%BIN%\x86_64-w64-mingw32-clang++.exe" (
    echo [ERROR] Local MSVCRT C++20 toolchain not found at "%BIN%"
    exit /b 1
)

if not exist "%ROOT%build" mkdir "%ROOT%build"
if not exist "%ROOT%dist" mkdir "%ROOT%dist"

set CXXFLAGS=-std=c++20 -Os -Wall -Wextra -Wpedantic -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0601 -DWINVER=0x0601
set LIBS=-luser32 -lgdi32 -lole32 -loleaut32 -luuid -lshell32 -lshlwapi -ladvapi32
set LDFLAGS=-mwindows -municode -static -s -Wl,--gc-sections %LIBS%
set CORE_SRCS="%ROOT%src\config.cpp" "%ROOT%src\explorer_tracker.cpp" "%ROOT%src\dialog_switcher.cpp" "%ROOT%src\log.cpp"
set SRCS="%ROOT%src\main.cpp" "%ROOT%src\app_controller.cpp" "%ROOT%src\tray_icon.cpp" "%ROOT%src\autostart.cpp" %CORE_SRCS%

if /i "%~1"=="test" goto :test

call :build_target x86_64-w64-mingw32 "%ROOT%dist\QuickJump-x64.exe"
if errorlevel 1 exit /b 1

call :build_target i686-w64-mingw32 "%ROOT%dist\QuickJump-x86.exe"
if errorlevel 1 exit /b 1

call :build_target aarch64-w64-mingw32 "%ROOT%dist\QuickJump-arm64.exe"
if errorlevel 1 exit /b 1

copy /Y "%ROOT%dist\QuickJump-x64.exe" "%ROOT%build\QuickJump.exe" >nul
rem Keep settings edited next to an exe you run from build\ or dist\; the zip always ships the defaults.
if not exist "%ROOT%build\quickjump.ini" copy /Y "%ROOT%quickjump.ini" "%ROOT%build\quickjump.ini" >nul
if not exist "%ROOT%dist\quickjump.ini" copy /Y "%ROOT%quickjump.ini" "%ROOT%dist\quickjump.ini" >nul

echo [PACK] %ROOT%dist\QuickJump-Portable.zip
powershell -NoProfile -Command "Compress-Archive -Force -DestinationPath '%ROOT%dist\QuickJump-Portable.zip' -Path '%ROOT%dist\QuickJump-x64.exe','%ROOT%dist\QuickJump-x86.exe','%ROOT%dist\QuickJump-arm64.exe','%ROOT%quickjump.ini','%ROOT%README.md'"
if errorlevel 1 exit /b 1

echo [OK] Built portable binaries:
dir "%ROOT%dist\QuickJump-*.exe" "%ROOT%dist\QuickJump-Portable.zip"
exit /b 0

:test
rem build.bat test [--explorer ^| --e2e]   (--e2e drives build\QuickJump.exe; build it first)
set TFLAGS=-std=c++20 -O1 -Wall -Wextra -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0601 -DWINVER=0x0601
echo [BUILD] tests
"%BIN%\x86_64-w64-mingw32-clang++.exe" %TFLAGS% "%ROOT%tests\dialog_host.cpp" -o "%ROOT%build\dialog_host.exe" -municode -static -lole32 -luuid -lshell32 -lcomdlg32
if errorlevel 1 exit /b 1
"%BIN%\x86_64-w64-mingw32-clang++.exe" %TFLAGS% "%ROOT%tests\integration_test.cpp" %CORE_SRCS% -o "%ROOT%build\integration_test.exe" -municode -static %LIBS%
if errorlevel 1 exit /b 1
if /i "%~2"=="--e2e" (
    "%ROOT%build\integration_test.exe" --e2e "%ROOT%build\QuickJump.exe"
) else (
    "%ROOT%build\integration_test.exe" %2
)
exit /b %errorlevel%

:build_target
set TRIPLE=%~1
set OUT=%~2
set RESOBJ=%ROOT%build\res_%TRIPLE%.o

echo [BUILD] %TRIPLE% -^> %OUT%
"%BIN%\%TRIPLE%-windres.exe" -I "%ROOT%res" "%ROOT%res\resource.rc" -O coff -o "%RESOBJ%"
if errorlevel 1 exit /b 1

"%BIN%\%TRIPLE%-clang++.exe" %CXXFLAGS% %SRCS% "%RESOBJ%" -o "%OUT%" %LDFLAGS%
if errorlevel 1 exit /b 1
exit /b 0
