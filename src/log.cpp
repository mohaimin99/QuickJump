#include "log.hpp"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <iterator>

namespace {

bool g_enabled = false;
std::wstring g_path;
constexpr LONGLONG kMaxLogBytes = 1024 * 1024;

} // namespace

void LogConfigure(const std::wstring& path, bool enabled) {
    g_path = path;
    g_enabled = enabled && !path.empty();
    if (!g_enabled) return;

    // Start over once the log grows large so it never needs manual cleanup.
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(g_path.c_str(), GetFileExInfoStandard, &fad)) {
        LARGE_INTEGER size;
        size.HighPart = static_cast<LONG>(fad.nFileSizeHigh);
        size.LowPart = fad.nFileSizeLow;
        if (size.QuadPart > kMaxLogBytes) DeleteFileW(g_path.c_str());
    }
}

bool LogEnabled() {
    return g_enabled;
}

const std::wstring& LogPath() {
    return g_path;
}

void Log(const wchar_t* fmt, ...) {
    if (!g_enabled) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1024];
    int prefix = _snwprintf(line, std::size(line), L"%02u:%02u:%02u.%03u ",
                            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (prefix < 0) return;

    va_list args;
    va_start(args, fmt);
    int body = _vsnwprintf(line + prefix, std::size(line) - prefix - 3, fmt, args);
    va_end(args);
    int len = body < 0 ? static_cast<int>(std::size(line)) - 3 : prefix + body;
    line[len++] = L'\r';
    line[len++] = L'\n';

    char utf8[sizeof(line) * 3 / sizeof(wchar_t)];
    int bytes = WideCharToMultiByte(CP_UTF8, 0, line, len, utf8, sizeof(utf8), nullptr, nullptr);
    if (bytes <= 0) return;

    HANDLE file = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, utf8, static_cast<DWORD>(bytes), &written, nullptr);
    CloseHandle(file);
}
