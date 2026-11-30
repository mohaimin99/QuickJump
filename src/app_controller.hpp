#pragma once

#include "config.hpp"
#include "explorer_tracker.hpp"

#include <windows.h>

class AppController {
public:
    static constexpr int kHotkeyJumpActive = 1;
    static constexpr int kHotkeyToggleEnabled = 2;
    static constexpr int kHotkeyReloadConfig = 3;

    bool Initialize(HWND hostHwnd, const std::wstring& configPath);
    void Shutdown();

    void ReloadConfig();
    void SetEnabled(bool enabled);
    bool IsEnabled() const { return enabled_; }
    const AppConfig& Config() const { return config_; }

    void OnHotkey(int hotkeyId);
    void OnWinEvent(DWORD event, HWND hwnd);

    void SetOnStateChangedCallback(void (*cb)(void*), void* userData) {
        onStateChanged_ = cb;
        onStateChangedUser_ = userData;
    }

private:
    void UpdateScopedHotkeys(HWND foregroundHwnd);
    void RegisterGlobalHotkeys();
    void UnregisterAllHotkeys();
    void JumpDialogToExplorer(HWND dialogHwnd, HWND explorerHwnd);
    static bool IsTransientShellWindow(HWND hwnd);

    HWND hostHwnd_ = nullptr;
    std::wstring configPath_;
    AppConfig config_;
    ExplorerTracker explorer_;

    HWINEVENTHOOK fgHook_ = nullptr;
    bool enabled_ = true;
    bool jumpHotkeyRegistered_ = false;

    HWND prevForeground_ = nullptr;
    HWND lastExplorerHwnd_ = nullptr;
    HWND armedDialog_ = nullptr;
    HWND armedExplorer_ = nullptr;
    ULONGLONG armedTick_ = 0;
    HWND lastJumpedDialog_ = nullptr;
    ULONGLONG lastJumpTick_ = 0;

    void (*onStateChanged_)(void*) = nullptr;
    void* onStateChangedUser_ = nullptr;
};
