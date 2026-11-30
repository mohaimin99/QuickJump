# QuickJump

Lightweight, UI-less Windows 7–11 utility that jumps any open File Dialog (Open / Save As / Select Folder / Browse for Folder) to a folder that is open in File Explorer — including Windows 11 tabs.

## How to use
- **Click-Switch** — with a File Dialog open, click an Explorer window or tab, then click back on the dialog: it jumps to that folder. The jump happens when you release the mouse button, so it never fights with your click.
- **Hotkey (`Ctrl+G` by default)** — in a File Dialog, press it to jump to the folder of the most recently used Explorer window. **Press again to cycle** through every folder open in Explorer (active tabs first, then background tabs).
- A filename you already typed is kept, and the dialog's Save/Open button is never pressed.

## Features
- **Native Win32/COM, C++20**: ~275 KB exe, ~1.8 MB private memory, 0% idle CPU (single-threaded and event-driven: no polling, no watcher threads).
- **No dependencies**: statically linked against the system `msvcrt.dll` — runs on Windows 7, 8, 8.1, 10, 11 (x64, x86, ARM64) with nothing to install.
- **Fast**: resolving Explorer's active tab takes ~1.5 ms, the dialog switch ~0–16 ms.
- **Context-scoped hotkey**: registered only while a File Dialog has focus, so it never hijacks shortcuts in other apps.
- **Robust**: every cross-process call has a timeout, so a busy or hung app can never freeze QuickJump; reconnects automatically when `explorer.exe` restarts.
- **Tray icon**: Pause/Resume (or double-click), Start with Windows, Open/Reload `quickjump.ini`, Exit. Set `show_tray_icon=false` for headless mode.

## Configuration (`quickjump.ini`, next to the exe, created on first run)
Changes are applied automatically the next time you switch windows after saving the file (or via tray → Reload).

```ini
[General]
click_switch=true              ; Click Explorer, then click the dialog to jump
show_tray_icon=true
focus_filename_after_jump=true ; Put the cursor in the File name box after a jump
click_switch_timeout_ms=0      ; Max ms between the two clicks (0 = unlimited)
cycle_on_repeat=true           ; Repeated hotkey presses cycle through all open folders
debug_log=false                ; Write quickjump.log next to the exe (for troubleshooting)

[Hotkeys]
jump_active=Ctrl+G             ; e.g. Ctrl+Shift+J, Alt+Down, Win+F2, Ctrl+Num5
toggle_enabled=                ; Optional global hotkeys (empty = disabled)
reload_config=
```
An invalid hotkey or a combination already taken by another program is reported with a tray notification.

## Command line
- `QuickJump.exe` — start (running it again while it is running reloads the settings).
- `QuickJump.exe --exit` — stop the running instance (useful for updates and scripts).

## Limitations
- Dialogs of apps running **as administrator** can't be controlled by a normal-user QuickJump (Windows UIPI); you get a one-time notification.
- Explorer locations that are not real folders (Home, This PC, Libraries, Recycle Bin) are skipped.
- Only the standard Windows dialogs are supported (not custom dialogs drawn by some apps, e.g. old Office or Qt/GTK dialogs).

## Building
Uses the portable `llvm-mingw` toolchain in `.toolchain/` (nothing installed system-wide):

```bat
build.bat                 :: dist\QuickJump-x64.exe, QuickJump-x86.exe, QuickJump-arm64.exe
build.bat test            :: config + cross-process dialog tests
build.bat test --explorer :: + Explorer window/tab resolution (opens one temp folder window)
build.bat test --e2e      :: + drives build\QuickJump.exe end to end (exit any running QuickJump first)
```

## How it works
- A single `SetWinEventHook(EVENT_SYSTEM_FOREGROUND)` tracks which window is active. Newly opened dialogs are activated *before* their controls exist, so they are re-checked every 40 ms until recognized.
- Explorer folders come from `IShellWindows` → `IShellBrowser` → active view's folder as an `IShellItem` (resolved inside explorer.exe, so no shell extensions load into QuickJump). The active Win11 tab is the topmost `ShellTabWindowClass`.
- Modern dialogs are navigated by sending the path + Enter straight to the address-bar edit (works while hidden, independent of focus and keyboard state). Legacy dialogs use the File name box (`path\` + OK) and restore your typed name. `SHBrowseForFolder` gets `BFFM_SETSELECTION` with the path written into the dialog's own process memory.
