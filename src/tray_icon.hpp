#pragma once

#include <windows.h>
#include <shellapi.h>

class AppController;

class TrayIcon {
public:
    static constexpr UINT kWmTrayCallback = WM_APP + 101;
    static constexpr UINT kCmdToggle = 1001;
    static constexpr UINT kCmdReload = 1002;
    static constexpr UINT kCmdOpenConfig = 1003;
    static constexpr UINT kCmdExit = 1004;

    bool Create(HWND hwnd, HINSTANCE hInst, AppController* controller);
    void Destroy();
    void UpdateState(bool visible, bool enabled);
    void ShowContextMenu();

private:
    static HICON CreateAppIcon(bool enabled);

    HWND hwnd_ = nullptr;
    AppController* controller_ = nullptr;
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
    bool lastEnabled_ = true;
    HICON activeIcon_ = nullptr;
    HICON pausedIcon_ = nullptr;
};
