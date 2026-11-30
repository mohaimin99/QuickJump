#pragma once

#include <windows.h>
#include <string>

struct HotkeySpec {
    UINT modifiers = 0; // MOD_CONTROL, MOD_ALT, MOD_SHIFT, MOD_WIN
    UINT vk = 0;        // Virtual-key code (0 = disabled)
    std::wstring raw;

    bool IsValid() const { return vk != 0; }
};

struct AppConfig {
    bool clickSwitch = true;
    bool showTrayIcon = true;
    bool focusFilenameAfterJump = true;
    DWORD clickSwitchTimeoutMs = 0; // 0 = no timeout

    HotkeySpec jumpActiveHotkey{MOD_CONTROL | MOD_NOREPEAT, 'G', L"Ctrl+G"};
    HotkeySpec toggleEnabledHotkey{};
    HotkeySpec reloadConfigHotkey{};
};

// Returns full path to quickjump.ini located beside QuickJump.exe.
std::wstring GetConfigFilePath();

// Loads quickjump.ini; creates a default file if missing.
AppConfig LoadOrCreateConfig(const std::wstring& path);

// Parses a hotkey string such as "Ctrl+G", "Ctrl+Shift+J", "Alt+Up".
bool ParseHotkeyString(const std::wstring& text, HotkeySpec& out);
