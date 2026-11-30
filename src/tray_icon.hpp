#pragma once

#include <windows.h>
#include <shellapi.h>
#include <string>

class TrayIcon {
public:
    static constexpr UINT kWmTrayCallback = WM_APP + 101;
    static constexpr UINT kCmdToggle = 1001;
    static constexpr UINT kCmdReload = 1002;
    static constexpr UINT kCmdOpenConfig = 1003;
    static constexpr UINT kCmdExit = 1004;
    static constexpr UINT kCmdAutostart = 1005;
    static constexpr UINT kCmdOpenLog = 1006;

    struct MenuState {
        bool enabled = true;
        bool autostart = false;
        bool hasLog = false;
        std::wstring hotkey;
    };

    void Create(HWND hwnd);
    void Destroy();
    void UpdateState(bool visible, bool enabled, const std::wstring& hotkey);
    // Explorer restarted: the shell forgot our icon, so it must be added again.
    void OnTaskbarCreated();
    void ShowContextMenu(const MenuState& state);
    // Balloon / toast notification; silently ignored when the icon is hidden.
    void Notify(const wchar_t* message, bool warning = true);

private:
    static HICON CreateAppIcon(bool enabled, int size);

    HWND hwnd_ = nullptr;
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
    bool visible_ = false;
    bool enabled_ = true;
    std::wstring hotkey_;
    HICON activeIcon_ = nullptr;
    HICON pausedIcon_ = nullptr;
};
