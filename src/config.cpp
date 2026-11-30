#include "config.hpp"

#include <cstring>
#include <cwchar>
#include <cwctype>

namespace {

std::wstring Trim(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring ToLower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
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
    if (t.empty() || !iswdigit(t[0])) return fallback;
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(t.c_str(), &end, 10);
    return (end && *end == L'\0') ? static_cast<DWORD>(v) : fallback;
}

bool AllDigits(const std::wstring& s, size_t from) {
    if (from >= s.size()) return false;
    for (size_t i = from; i < s.size(); ++i) {
        if (!iswdigit(s[i])) return false;
    }
    return true;
}

UINT ParseKeyToken(const std::wstring& low) {
    if (low.empty()) return 0;

    if (low.size() == 1) {
        wchar_t ch = low[0];
        if (ch >= L'a' && ch <= L'z') return static_cast<UINT>(L'A' + (ch - L'a'));
        if (ch >= L'0' && ch <= L'9') return static_cast<UINT>(ch);
        SHORT vkScan = VkKeyScanW(ch); // Punctuation keys of the current keyboard layout
        if (vkScan != -1) return static_cast<UINT>(LOBYTE(vkScan));
        return 0;
    }

    if (low[0] == L'f' && low.size() <= 3 && AllDigits(low, 1)) {
        long fnum = wcstol(low.c_str() + 1, nullptr, 10);
        if (fnum >= 1 && fnum <= 24) return static_cast<UINT>(VK_F1 + (fnum - 1));
        return 0;
    }

    for (const wchar_t* prefix : {L"numpad", L"num"}) {
        size_t n = wcslen(prefix);
        if (low.size() == n + 1 && low.compare(0, n, prefix) == 0 && AllDigits(low, n)) {
            return static_cast<UINT>(VK_NUMPAD0 + (low[n] - L'0'));
        }
    }

    struct Named { const wchar_t* name; UINT vk; };
    static constexpr Named kNamed[] = {
        {L"space", VK_SPACE},     {L"tab", VK_TAB},         {L"enter", VK_RETURN},
        {L"return", VK_RETURN},   {L"esc", VK_ESCAPE},      {L"escape", VK_ESCAPE},
        {L"backspace", VK_BACK},  {L"back", VK_BACK},       {L"insert", VK_INSERT},
        {L"ins", VK_INSERT},      {L"delete", VK_DELETE},   {L"del", VK_DELETE},
        {L"home", VK_HOME},       {L"end", VK_END},         {L"pageup", VK_PRIOR},
        {L"pgup", VK_PRIOR},      {L"pagedown", VK_NEXT},   {L"pgdn", VK_NEXT},
        {L"left", VK_LEFT},       {L"right", VK_RIGHT},     {L"up", VK_UP},
        {L"down", VK_DOWN},       {L"pause", VK_PAUSE},     {L"apps", VK_APPS},
        {L"menu", VK_APPS},       {L"numpadadd", VK_ADD},   {L"numpadsub", VK_SUBTRACT},
        {L"numpadmult", VK_MULTIPLY}, {L"numpaddiv", VK_DIVIDE},
    };
    for (const Named& n : kNamed) {
        if (low == n.name) return n.vk;
    }
    return 0;
}

std::wstring ReadIniString(const std::wstring& file, const wchar_t* section, const wchar_t* key, const wchar_t* defVal) {
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(section, key, defVal, buf, static_cast<DWORD>(std::size(buf)), file.c_str());
    return buf;
}

void ReadHotkey(const std::wstring& file, const wchar_t* key, const wchar_t* defVal, HotkeySpec& target, std::wstring& problems) {
    std::wstring text = ReadIniString(file, L"Hotkeys", key, defVal);
    HotkeySpec parsed;
    if (ParseHotkeyString(text, parsed)) {
        target = parsed;
        return;
    }
    if (!problems.empty()) problems += L"\n";
    problems += key;
    problems += L"=";
    problems += Trim(text);
    problems += L" is not a valid hotkey";
}

void WriteDefaultConfig(const std::wstring& path) {
    // ASCII content keeps the file valid for GetPrivateProfileString in any editor encoding.
    // The leading comment line also absorbs a UTF-8 BOM if an editor adds one.
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    const char* content =
        "; QuickJump configuration file\r\n"
        "; Changes are applied automatically when this file is saved.\r\n\r\n"
        "[General]\r\n"
        "; Click an Explorer window/tab, then click back on a File Dialog to jump there\r\n"
        "click_switch=true\r\n"
        "; Show minimal tray icon (set false for headless mode)\r\n"
        "show_tray_icon=true\r\n"
        "; Move keyboard focus to the File Name box after jumping\r\n"
        "focus_filename_after_jump=true\r\n"
        "; Max ms between clicking Explorer and clicking the File Dialog (0 = unlimited)\r\n"
        "click_switch_timeout_ms=0\r\n"
        "; Pressing jump_active again in the same dialog cycles through all open Explorer folders/tabs\r\n"
        "cycle_on_repeat=true\r\n"
        "; Write diagnostics to quickjump.log beside QuickJump.exe\r\n"
        "debug_log=false\r\n\r\n"
        "[Hotkeys]\r\n"
        "; Examples: Ctrl+G, Ctrl+Shift+J, Alt+Down, Win+F2, Ctrl+Num5\r\n"
        "; Active only while a File Dialog is focused, so it never hijacks other apps\r\n"
        "jump_active=Ctrl+G\r\n"
        "; Optional global hotkeys (leave empty to disable)\r\n"
        "toggle_enabled=\r\n"
        "reload_config=\r\n";

    DWORD written = 0;
    WriteFile(hFile, content, static_cast<DWORD>(strlen(content)), &written, nullptr);
    CloseHandle(hFile);
}

} // namespace

std::wstring GetExeDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) return {};
        if (len < path.size()) {
            path.resize(len);
            break;
        }
        path.resize(path.size() * 2);
    }
    size_t slash = path.find_last_of(L"\\/");
    path.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return path;
}

std::wstring GetConfigFilePath() {
    return GetExeDirectory() + L"quickjump.ini";
}

bool ParseHotkeyString(const std::wstring& text, HotkeySpec& out) {
    out = HotkeySpec{};
    std::wstring trimmed = Trim(text);
    if (trimmed.empty()) return true; // Intentionally disabled

    UINT mods = MOD_NOREPEAT;
    UINT vk = 0;
    size_t start = 0;
    while (start <= trimmed.size()) {
        size_t plus = trimmed.find(L'+', start);
        if (plus == std::wstring::npos) plus = trimmed.size();
        std::wstring tok = ToLower(Trim(trimmed.substr(start, plus - start)));
        start = plus + 1;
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
            if (vk != 0) return false; // Only one non-modifier key allowed
            vk = ParseKeyToken(tok);
            if (vk == 0) return false;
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
    cfg.cycleOnRepeat = ParseBool(ReadIniString(path, L"General", L"cycle_on_repeat", L"true"), true);
    cfg.debugLog = ParseBool(ReadIniString(path, L"General", L"debug_log", L"false"), false);
    cfg.clickSwitchTimeoutMs = ParseDword(ReadIniString(path, L"General", L"click_switch_timeout_ms", L"0"), 0);

    ReadHotkey(path, L"jump_active", L"Ctrl+G", cfg.jumpActiveHotkey, cfg.problems);
    ReadHotkey(path, L"toggle_enabled", L"", cfg.toggleEnabledHotkey, cfg.problems);
    ReadHotkey(path, L"reload_config", L"", cfg.reloadConfigHotkey, cfg.problems);

    return cfg;
}
