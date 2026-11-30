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

set CXXFLAGS=-std=c++20 -Os -Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0601 -DWINVER=0x0601
set LDFLAGS=-mwindows -municode -static -s -Wl,--gc-sections -luser32 -lgdi32 -lole32 -loleaut32 -luuid -lshell32 -lshlwapi
set SRCS="%ROOT%src\main.cpp" "%ROOT%src\config.cpp" "%ROOT%src\explorer_tracker.cpp" "%ROOT%src\dialog_switcher.cpp" "%ROOT%src\app_controller.cpp" "%ROOT%src\tray_icon.cpp"

call :build_target x86_64-w64-mingw32 "%ROOT%dist\QuickJump-x64.exe"
if errorlevel 1 exit /b 1

call :build_target i686-w64-mingw32 "%ROOT%dist\QuickJump-x86.exe"
if errorlevel 1 exit /b 1

call :build_target aarch64-w64-mingw32 "%ROOT%dist\QuickJump-arm64.exe"
if errorlevel 1 exit /b 1

copy /Y "%ROOT%dist\QuickJump-x64.exe" "%ROOT%build\QuickJump.exe" >nul
copy /Y "%ROOT%quickjump.ini" "%ROOT%build\quickjump.ini" >nul
copy /Y "%ROOT%quickjump.ini" "%ROOT%dist\quickjump.ini" >nul

echo [OK] Built portable binaries:
dir "%ROOT%dist\QuickJump-*.exe"
exit /b 0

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
