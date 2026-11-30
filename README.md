# QuickJump

Lightweight, UI-less Windows 7–11 C++20 utility to jump open File Dialogs (Open / Save As / Select Folder) to your active File Explorer folder or tab.

## Features
- **Zero-bloat native Win32/COM (`C++20`)**: ~1.7 MB private RAM, 0% idle CPU (`SetWinEventHook`, no polling).
- **Zero External Dependencies (True Portable)**: Statically linked C++ runtime targeting Windows's built-in `msvcrt.dll`—runs out of the box on Windows 7, 8, 8.1, 10, and 11 with no UCRT or Visual C++ Redistributable required.
- **Windows 11 Multi-Tab Aware**: Uses `ShellTabWindowClass` + `IShellWindows` + `IShellBrowser::GetWindow` live on demand so tabs opened later in an existing Explorer window always resolve accurately.
- **Click-Switch**: Dialog opens normally; click an Explorer window/tab, then click back onto the File Dialog to jump immediately.
- **Context-Scoped Hotkey (`Ctrl+G` default)**: Active *only* while a File Dialog is focused so it never hijacks shortcuts in other apps.
- **Filename Preserving**: Navigates via the dialog's Address Bar (`Breadcrumb Parent` / `Edit`) with legacy/filename-preserving fallback.
- **Minimal Tray Icon & `quickjump.ini`**: Pause/Resume, Reload Config, Open INI, Exit (or set `show_tray_icon=false` for headless mode).

## Portable Builds
Run `build.bat` (uses local portable `llvm-mingw` in `.toolchain/`, nothing installed to `C:`):

```bat
build.bat
```

Portable outputs in `dist\`:
- `QuickJump-x64.exe` — 64-bit Windows 7 / 8 / 8.1 / 10 / 11 (recommended for most PCs)
- `QuickJump-x86.exe` — 32-bit universal (runs on 32-bit and 64-bit Windows 7–11, plus ARM64 emulation)
- `QuickJump-arm64.exe` — Native Windows 11 ARM64
- `quickjump.ini` — Place next to the `.exe` (auto-created with defaults if missing)

## Configuration (`quickjump.ini`)
```ini
[General]
click_switch=true
show_tray_icon=true
focus_filename_after_jump=true
click_switch_timeout_ms=0

[Hotkeys]
jump_active=Ctrl+G
toggle_enabled=
reload_config=
```
