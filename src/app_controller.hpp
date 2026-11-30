#pragma once

#include "config.hpp"
#include "explorer_tracker.hpp"

#include <windows.h>
#include <string>

class AppController {
public:
    static constexpr int kHotkeyJumpActive = 1;
    static constexpr int kHotkeyToggleEnabled = 2;
    static constexpr int kHotkeyReloadConfig = 3;

    // Timers on the host window; main.cpp forwards WM_TIMER for these IDs.
    static constexpr UINT_PTR kTimerDialogProbe = 1;
    static constexpr UINT_PTR kTimerPendingJump = 2;

    struct Callbacks {
        void (*stateChanged)(void* user) = nullptr;
        void (*notify)(void* user, const wchar_t* message) = nullptr;
        void* user = nullptr;
    };

    bool Initialize(HWND hostHwnd, const std::wstring& configPath, const Callbacks& callbacks);
    void Shutdown();

    void ReloadConfig();
    void SetEnabled(bool enabled);
    bool IsEnabled() const { return enabled_; }
    const AppConfig& Config() const { return config_; }

    void OnHotkey(int hotkeyId);
    void OnTimer(UINT_PTR timerId);
    void OnForegroundChanged(HWND hwnd);

private:
    void ApplyConfig();
    bool ConfigFileChanged() const;
    void RegisterGlobalHotkeys();
    void UnregisterAllHotkeys();
    void SyncJumpHotkey(bool foregroundIsFileDialog);
    void StartDialogProbe(HWND dlg);
    void StopDialogProbe();
    void Disarm();
    HWND LastExplorer() const;
    void JumpFromHotkey(HWND dialog);
    void JumpFromClick(HWND dialog, HWND explorer);
    void QueueJump(HWND dialog, std::wstring path, bool waitForMouseRelease);
    void CancelPendingJump();
    void ExecutePendingJump();
    void FlushDeferredForeground();
    void Notify(const std::wstring& message);
    void NotifyStateChanged();
    static bool IsTransientShellWindow(HWND hwnd);

    HWND hostHwnd_ = nullptr;
    std::wstring configPath_;
    FILETIME configWriteTime_{};
    AppConfig config_;
    ExplorerTracker explorer_;
    Callbacks callbacks_;

    HWINEVENTHOOK fgHook_ = nullptr;
    bool enabled_ = true;
    bool jumpHotkeyRegistered_ = false;
    bool warnedHotkeyConflict_ = false;
    bool warnedElevated_ = false;

    // COM calls into Explorer pump messages, so a foreground event can arrive mid-jump; it is replayed afterwards.
    bool busy_ = false;
    HWND deferredForeground_ = nullptr;

    HWND lastExplorer_ = nullptr; // Most recently activated Explorer window
    HWND lastDialog_ = nullptr;   // Most recently activated #32770 (may still be building its controls)

    HWND probeDialog_ = nullptr;  // Activated #32770 whose file-dialog controls have not appeared yet
    ULONGLONG probeDeadline_ = 0;

    HWND armedDialog_ = nullptr;  // Click-Switch: jump this dialog when it is activated again...
    HWND armedExplorer_ = nullptr; // ...to the active tab of this Explorer window
    ULONGLONG armedTick_ = 0;

    HWND cycleDialog_ = nullptr;  // Repeated hotkey presses in this dialog walk through all open folders
    std::wstring cyclePath_;

    HWND pendingDialog_ = nullptr; // Jump waiting for the activating mouse click to finish
    std::wstring pendingPath_;
    ULONGLONG pendingDeadline_ = 0;

    HWND lastJumpDialog_ = nullptr;
    ULONGLONG lastJumpTick_ = 0;
};
