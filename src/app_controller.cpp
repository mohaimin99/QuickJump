#include "app_controller.hpp"
#include "dialog_switcher.hpp"

#include <cwchar>

namespace {

AppController* g_instance = nullptr;

void CALLBACK WinEventProc(
    HWINEVENTHOOK /*hook*/,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD /*eventThread*/,
    DWORD /*eventTime*/) {
    if (!g_instance || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (!hwnd) return;
    g_instance->OnWinEvent(event, hwnd);
}

std::wstring GetClass(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t cls[128] = {};
    int len = GetClassNameW(hwnd, cls, 127);
    return len > 0 ? std::wstring(cls, len) : std::wstring{};
}

} // namespace

bool AppController::Initialize(HWND hostHwnd, const std::wstring& configPath) {
    hostHwnd_ = hostHwnd;
    configPath_ = configPath;
    g_instance = this;

    config_ = LoadOrCreateConfig(configPath_);
    RegisterGlobalHotkeys();

    fgHook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    HWND fg = GetForegroundWindow();
    if (fg) {
        if (ExplorerTracker::IsExplorerWindow(fg)) {
            lastExplorerHwnd_ = fg;
        }
        prevForeground_ = fg;
        UpdateScopedHotkeys(fg);
    }

    return fgHook_ != nullptr;
}

void AppController::Shutdown() {
    if (fgHook_) {
        UnhookWinEvent(fgHook_);
        fgHook_ = nullptr;
    }
    UnregisterAllHotkeys();
    g_instance = nullptr;
}

void AppController::ReloadConfig() {
    UnregisterAllHotkeys();
    config_ = LoadOrCreateConfig(configPath_);
    RegisterGlobalHotkeys();
    UpdateScopedHotkeys(GetForegroundWindow());
    if (onStateChanged_) onStateChanged_(onStateChangedUser_);
}

void AppController::SetEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    if (!enabled_) {
        armedDialog_ = nullptr;
        armedExplorer_ = nullptr;
        if (jumpHotkeyRegistered_) {
            UnregisterHotKey(hostHwnd_, kHotkeyJumpActive);
            jumpHotkeyRegistered_ = false;
        }
    } else {
        UpdateScopedHotkeys(GetForegroundWindow());
    }
    if (onStateChanged_) onStateChanged_(onStateChangedUser_);
}

void AppController::RegisterGlobalHotkeys() {
    auto tryReg = [&](int id, const HotkeySpec& spec) {
        if (!spec.IsValid()) return;
        if (!RegisterHotKey(hostHwnd_, id, spec.modifiers, spec.vk)) {
            RegisterHotKey(hostHwnd_, id, spec.modifiers & ~MOD_NOREPEAT, spec.vk);
        }
    };
    tryReg(kHotkeyToggleEnabled, config_.toggleEnabledHotkey);
    tryReg(kHotkeyReloadConfig, config_.reloadConfigHotkey);
}

void AppController::UnregisterAllHotkeys() {
    if (jumpHotkeyRegistered_) {
        UnregisterHotKey(hostHwnd_, kHotkeyJumpActive);
        jumpHotkeyRegistered_ = false;
    }
    UnregisterHotKey(hostHwnd_, kHotkeyToggleEnabled);
    UnregisterHotKey(hostHwnd_, kHotkeyReloadConfig);
}

void AppController::UpdateScopedHotkeys(HWND foregroundHwnd) {
    bool shouldRegister = enabled_ && config_.jumpActiveHotkey.IsValid() && DialogSwitcher::IsFileDialog(foregroundHwnd);
    if (shouldRegister && !jumpHotkeyRegistered_) {
        if (RegisterHotKey(hostHwnd_, kHotkeyJumpActive,
                config_.jumpActiveHotkey.modifiers, config_.jumpActiveHotkey.vk) ||
            RegisterHotKey(hostHwnd_, kHotkeyJumpActive,
                config_.jumpActiveHotkey.modifiers & ~MOD_NOREPEAT, config_.jumpActiveHotkey.vk)) {
            jumpHotkeyRegistered_ = true;
        }
    } else if (!shouldRegister && jumpHotkeyRegistered_) {
        UnregisterHotKey(hostHwnd_, kHotkeyJumpActive);
        jumpHotkeyRegistered_ = false;
    }
}

bool AppController::IsTransientShellWindow(HWND hwnd) {
    std::wstring cls = GetClass(hwnd);
    return cls == L"Shell_TrayWnd" ||
           cls == L"TaskListThumbnailWnd" ||
           cls == L"XamlExplorerHostIslandWindow" ||
           cls == L"MultitaskingViewFrame" ||
           cls == L"ForegroundStaging" ||
           cls == L"#32768"; // Popup menu
}

void AppController::JumpDialogToExplorer(HWND dialogHwnd, HWND explorerHwnd) {
    if (!dialogHwnd || !IsWindow(dialogHwnd)) return;

    std::wstring folder = explorer_.ResolveActiveFolderPath(explorerHwnd);
    if (folder.empty()) return;

    DialogSwitcher::SwitchFolder(dialogHwnd, folder, config_.focusFilenameAfterJump);
    lastJumpedDialog_ = dialogHwnd;
    lastJumpTick_ = GetTickCount64();
}

void AppController::OnHotkey(int hotkeyId) {
    if (hotkeyId == kHotkeyToggleEnabled) {
        SetEnabled(!enabled_);
        return;
    }
    if (hotkeyId == kHotkeyReloadConfig) {
        ReloadConfig();
        return;
    }
    if (hotkeyId == kHotkeyJumpActive && enabled_) {
        HWND fg = GetForegroundWindow();
        if (DialogSwitcher::IsFileDialog(fg)) {
            armedDialog_ = nullptr;
            armedExplorer_ = nullptr;
            JumpDialogToExplorer(fg, lastExplorerHwnd_);
        }
    }
}

void AppController::OnWinEvent(DWORD event, HWND hwnd) {
    if (event != EVENT_SYSTEM_FOREGROUND) return;
    if (!hwnd || !IsWindow(hwnd)) return;

    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root && IsWindow(root)) hwnd = root;

    // Ignore transient shell overlays (Alt+Tab, Start, Taskbar) so Click-Switch isn't broken.
    if (IsTransientShellWindow(hwnd)) {
        UpdateScopedHotkeys(hwnd);
        return;
    }

    if (ExplorerTracker::IsExplorerWindow(hwnd)) {
        lastExplorerHwnd_ = hwnd;

        if (enabled_ && config_.clickSwitch) {
            if (prevForeground_ && DialogSwitcher::IsFileDialog(prevForeground_)) {
                // Transition: File Dialog -> Explorer
                armedDialog_ = prevForeground_;
                armedExplorer_ = hwnd;
                armedTick_ = GetTickCount64();
            } else if (armedDialog_ && IsWindow(armedDialog_) && DialogSwitcher::IsFileDialog(armedDialog_)) {
                // Transition: Explorer 1 -> Explorer 2 while still armed for the same Dialog
                armedExplorer_ = hwnd;
                armedTick_ = GetTickCount64();
            }
        }

        prevForeground_ = hwnd;
        UpdateScopedHotkeys(hwnd);
        return;
    }

    if (DialogSwitcher::IsFileDialog(hwnd)) {
        UpdateScopedHotkeys(hwnd);

        bool shouldJump = false;
        HWND targetExplorer = nullptr;
        if (enabled_ && config_.clickSwitch && armedDialog_ == hwnd && armedExplorer_ && IsWindow(armedExplorer_)) {
            ULONGLONG now = GetTickCount64();
            bool withinTimeout = (config_.clickSwitchTimeoutMs == 0) || (now - armedTick_ <= config_.clickSwitchTimeoutMs);
            bool outsideCooldown = !(lastJumpedDialog_ == hwnd && (now - lastJumpTick_ < 250));
            if (withinTimeout && outsideCooldown) {
                shouldJump = true;
                targetExplorer = armedExplorer_;
            }
        }

        armedDialog_ = nullptr;
        armedExplorer_ = nullptr;
        prevForeground_ = hwnd;

        if (shouldJump) {
            JumpDialogToExplorer(hwnd, targetExplorer);
        }
        return;
    }

    // If user Alt+Tabs or clicks taskbar for the modal dialog's disabled owner window, keep Click-Switch armed.
    if (armedDialog_ && IsWindow(armedDialog_)) {
        HWND owner = GetWindow(armedDialog_, GW_OWNER);
        if (hwnd == owner || GetLastActivePopup(hwnd) == armedDialog_) {
            return;
        }
    }

    // Foreground moved to an unrelated application window: disarm Click-Switch.
    armedDialog_ = nullptr;
    armedExplorer_ = nullptr;
    prevForeground_ = hwnd;
    UpdateScopedHotkeys(hwnd);
}
