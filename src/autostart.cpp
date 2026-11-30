#include "autostart.hpp"

#include <windows.h>
#include <string>

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"QuickJump";

std::wstring QuotedExePath() {
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return L"\"" + std::wstring(path, len) + L"\"";
}

} // namespace

bool IsAutostartEnabled() {
    wchar_t value[MAX_PATH * 2 + 8] = {};
    DWORD bytes = sizeof(value) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kValueName, RRF_RT_REG_SZ, nullptr, value, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    // Only "enabled" when the entry points at this copy of QuickJump (portable copies may move).
    std::wstring expected = QuotedExePath();
    return CompareStringOrdinal(value, -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool SetAutostartEnabled(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS status;
    if (enable) {
        std::wstring command = QuotedExePath();
        status = RegSetValueExW(key, kValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, kValueName);
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}
