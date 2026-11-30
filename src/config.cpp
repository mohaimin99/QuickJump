#include "config.hpp"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <vector>

namespace {

std::wstring Trim(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    return s;
}

bool ParseBool(const std::wstring& s, bool fallback) {
    std::wstring low = ToLower(Trim(s));
    if (low == L"1" || low == L"true" || low == L"yes" || low == L"on") return true;
    if (low == L"0" || low == L"false" || low == L"no" || low == L"off") return false;
    return fallback;
}

DWORD ParseDword(const std::wstring& s, DWORD fallback) {
    std::wstring t = Trim(s);
    if (t.empty()) return fallback;
    try {
        unsigned long v = std::stoul(t);
        return static_cast<DWORD>(v);
    } catch (...) {
        return fallback;
    }
}

UINT ParseKeyToken(const std::wstring& token) {
    std::wstring low = ToLower(Trim(token));
    if (low.empty()) return 0;

    if (low.size() == 1) {
        wchar_t ch = low[0];
        if (ch >= L'a' && ch <= L'z') return static_cast<UINT>(L'A' + (ch - L'a'));
        if (ch >= L'0' && ch <= L'9') return static_cast<UINT>(ch);
        SHORT vkScan = VkKeyScanW(ch);
        if (vkScan != -1) return static_cast<UINT>(LOBYTE(vkScan));
    }

    if (low[0] == L'f' && low.size() >= 2 && low.size() <= 3) {
        bool allDigits = std::all_of(low.begin() + 1, low.end(), iswdigit);
        if (allDigits) {
            int fnum = std::stoi(low.substr(1));
            if (fnum >= 1 && fnum <= 24) return static_cast<UINT>(VK_F1 + (fnum - 1));
        }
    }

    if (low == L"space") return VK_SPACE;
    if (low == L"tab") return VK_TAB;
    if (low == L"enter" || low == L"return") return VK_RETURN;
    if (low == L"esc" || low == L"escape") return VK_ESCAPE;
    if (low == L"backspace" || low == L"back") return VK_BACK;
    if (low == L"insert" || low == L"ins") return VK_INSERT;
    if (low == L"delete" || low == L"del") return VK_DELETE;
    if (low == L"home") return VK_HOME;
    if (low == L"end") return VK_END;
    if (low == L"pageup" || low == L"pgup") return VK_PRIOR;
    if (low == L"pagedown" || low == L"pgdn") return VK_NEXT;
    if (low == L"left") return VK_LEFT;
    if (low == L"right") return VK_RIGHT;
    if (low == L"up") return VK_UP;
    if (low == L"down") return VK_DOWN;

    return 0;
}

std::wstring ReadIniString(const std::wstring& file, const wchar_t* section, const wchar_t* key, const wchar_t* defVal) {
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(section, key, defVal, buf, static_cast<DWORD>(std::size(buf)), file.c_str());
    return buf;
}

void WriteDefaultConfig(const std::wstring& path) {
    // Write UTF-8 (ASCII-compatible) INI file with clear defaults.
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    const char* content =
        "; QuickJump configuration file\r\n"
        "; Reload via tray menu or reload_config hotkey.\r\n\r\n"
        "[General]\r\n"
        "; Click an Explorer window/tab, then click a File Dialog to jump automatically\r\n"
        "click_switch=true\r\n"
        "; Show minimal tray icon (set false for headless mode)\r\n"
        "show_tray_icon=true\r\n"
        "; Restore keyboard focus to File Name input after jumping\r\n"
        "focus_filename_after_jump=true\r\n"
        "; Max ms between clicking Explorer and clicking File Dialog (0 = unlimited)\r\n"
        "click_switch_timeout_ms=0\r\n\r\n"
        "[Hotkeys]\r\n"
        "; Context hotkey active only while a File Dialog is focused\r\n"
        "jump_active=Ctrl+G\r\n"
        "; Optional global hotkeys (leave empty to disable)\r\n"
        "toggle_enabled=\r\n"
        "reload_config=\r\n";

    DWORD written = 0;
    WriteFile(hFile, content, static_cast<DWORD>(strlen(content)), &written, nullptr);
    CloseHandle(hFile);
}

} // namespace

std::wstring GetConfigFilePath() {
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring path(exePath, len);
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        path.resize(slash + 1);
    } else {
        path.clear();
    }
    path += L"quickjump.ini";
    return path;
}

bool ParseHotkeyString(const std::wstring& text, HotkeySpec& out) {
    out = HotkeySpec{};
    std::wstring trimmed = Trim(text);
    if (trimmed.empty()) return true; // Intentionally disabled

    std::wstringstream ss(trimmed);
    std::wstring part;
    UINT mods = MOD_NOREPEAT;
    UINT vk = 0;

    while (std::getline(ss, part, L'+')) {
        std::wstring tok = ToLower(Trim(part));
        if (tok.empty()) continue;

        if (tok == L"ctrl" || tok == L"control") {
            mods |= MOD_CONTROL;
        } else if (tok == L"alt") {
            mods |= MOD_ALT;
        } else if (tok == L"shift") {
            mods |= MOD_SHIFT;
        } else if (tok == L"win" || tok == L"super") {
            mods |= MOD_WIN;
        } else {
            UINT parsedVk = ParseKeyToken(tok);
            if (parsedVk == 0) return false;
            vk = parsedVk;
        }
    }

    if (vk == 0) return false;
    out.modifiers = mods;
    out.vk = vk;
    out.raw = trimmed;
    return true;
}

AppConfig LoadOrCreateConfig(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WriteDefaultConfig(path);
    }

    AppConfig cfg;
    cfg.clickSwitch = ParseBool(ReadIniString(path, L"General", L"click_switch", L"true"), true);
    cfg.showTrayIcon = ParseBool(ReadIniString(path, L"General", L"show_tray_icon", L"true"), true);
    cfg.focusFilenameAfterJump = ParseBool(ReadIniString(path, L"General", L"focus_filename_after_jump", L"true"), true);
    cfg.clickSwitchTimeoutMs = ParseDword(ReadIniString(path, L"General", L"click_switch_timeout_ms", L"0"), 0);

    HotkeySpec parsed;
    std::wstring jumpStr = ReadIniString(path, L"Hotkeys", L"jump_active", L"Ctrl+G");
    if (ParseHotkeyString(jumpStr, parsed)) {
        cfg.jumpActiveHotkey = parsed;
    }

    std::wstring toggleStr = ReadIniString(path, L"Hotkeys", L"toggle_enabled", L"");
    if (ParseHotkeyString(toggleStr, parsed)) {
        cfg.toggleEnabledHotkey = parsed;
    }

    std::wstring reloadStr = ReadIniString(path, L"Hotkeys", L"reload_config", L"");
    if (ParseHotkeyString(reloadStr, parsed)) {
        cfg.reloadConfigHotkey = parsed;
    }

    return cfg;
}
