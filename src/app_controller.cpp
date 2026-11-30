#include "app_controller.hpp"
#include "dialog_switcher.hpp"
#include "log.hpp"

#include <iterator>

namespace {

AppController* g_instance = nullptr;

constexpr UINT kProbeIntervalMs = 40;       // New dialogs build their controls 50-300 ms after activation
constexpr ULONGLONG kProbeWindowMs = 5000;
constexpr UINT kPendingPollMs = 15;
constexpr ULONGLONG kMaxMouseWaitMs = 2000; // Then jump anyway (e.g. user keeps dragging the dialog)
constexpr ULONGLONG kJumpCooldownMs = 300;

void CALLBACK WinEventProc(
    HWINEVENTHOOK /*hook*/,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD /*eventThread*/,
    DWORD /*eventTime*/) {
    if (!g_instance || event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (!hwnd) return;
    g_instance->OnForegroundChanged(hwnd);
}

struct BusyGuard {
    bool& flag;
    explicit BusyGuard(bool& f) : flag(f) { flag = true; }
    ~BusyGuard() { flag = false; }
    BusyGuard(const BusyGuard&) = delete;
    BusyGuard& operator=(const BusyGuard&) = delete;
};

HWND RootOf(HWND hwnd) {
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    return root ? root : hwnd;
}

std::wstring ClassOf(HWND hwnd) {
    wchar_t cls[128] = {};
    int len = hwnd ? GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) : 0;
    return std::wstring(cls, len > 0 ? len : 0);
}

bool MouseButtonsDown() {
    return ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
}

FILETIME WriteTimeOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) ? fad.ftLastWriteTime : FILETIME{};
}

std::wstring NextFolder(const std::vector<ExplorerFolder>& folders, const std::wstring& current) {
    if (folders.empty()) return {};
    for (size_t i = 0; i < folders.size(); ++i) {
        if (ExplorerTracker::SamePath(folders[i].path, current)) return folders[(i + 1) % folders.size()].path;
    }
    return folders.front().path;
}

const wchar_t* ResultName(SwitchResult r) {
    switch (r) {
    case SwitchResult::Ok: return L"ok";
    case SwitchResult::NotFileDialog: return L"not a file dialog";
    case SwitchResult::AccessDenied: return L"access denied (elevated app)";
    case SwitchResult::Failed: return L"failed (dialog busy or closed)";
    }
    return L"?";
}

} // namespace

bool AppController::Initialize(HWND hostHwnd, const std::wstring& configPath, const Callbacks& callbacks) {
    hostHwnd_ = hostHwnd;
    configPath_ = configPath;
    callbacks_ = callbacks;
    g_instance = this;

    config_ = LoadOrCreateConfig(configPath_);
    configWriteTime_ = WriteTimeOf(configPath_);
    ApplyConfig();

    fgHook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!fgHook_) Log(L"SetWinEventHook failed (%lu)", GetLastError());

    if (HWND fg = GetForegroundWindow()) OnForegroundChanged(fg);
    return fgHook_ != nullptr;
}

void AppController::Shutdown() {
    if (fgHook_) {
        UnhookWinEvent(fgHook_);
        fgHook_ = nullptr;
    }
    StopDialogProbe();
    CancelPendingJump();
    UnregisterAllHotkeys();
    explorer_.Reset();
    g_instance = nullptr;
    Log(L"Exit");
}

void AppController::ReloadConfig() {
    UnregisterAllHotkeys();
    config_ = LoadOrCreateConfig(configPath_);
    configWriteTime_ = WriteTimeOf(configPath_);
    warnedHotkeyConflict_ = false;
    ApplyConfig();
}

void AppController::ApplyConfig() {
    size_t slash = configPath_.find_last_of(L"\\/");
    LogConfigure(configPath_.substr(0, slash == std::wstring::npos ? 0 : slash + 1) + L"quickjump.log", config_.debugLog);
    Log(L"Config: jump_active=%ls click_switch=%d cycle_on_repeat=%d focus_filename=%d timeout=%lu",
        config_.jumpActiveHotkey.raw.c_str(), config_.clickSwitch, config_.cycleOnRepeat,
        config_.focusFilenameAfterJump, config_.clickSwitchTimeoutMs);

    if (!config_.clickSwitch) Disarm();
    RegisterGlobalHotkeys();
    SyncJumpHotkey(DialogSwitcher::IsFileDialog(RootOf(GetForegroundWindow())));
    NotifyStateChanged();

    if (!config_.problems.empty()) {
        Log(L"Config problems: %ls", config_.problems.c_str());
        Notify(L"quickjump.ini: " + config_.problems);
    }
}

bool AppController::ConfigFileChanged() const {
    FILETIME current = WriteTimeOf(configPath_);
    return CompareFileTime(&configWriteTime_, &current) != 0;
}

void AppController::SetEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    Log(enabled_ ? L"Resumed" : L"Paused");
    if (!enabled_) {
        Disarm();
        CancelPendingJump();
        StopDialogProbe();
    }
    SyncJumpHotkey(DialogSwitcher::IsFileDialog(RootOf(GetForegroundWindow())));
    NotifyStateChanged();
}

void AppController::RegisterGlobalHotkeys() {
    auto tryReg = [&](int id, const HotkeySpec& spec, const wchar_t* name) {
        if (!spec.IsValid()) return;
        if (RegisterHotKey(hostHwnd_, id, spec.modifiers, spec.vk)) return;
        Log(L"RegisterHotKey %ls=%ls failed (%lu)", name, spec.raw.c_str(), GetLastError());
        Notify(spec.raw + L" (" + name + L") is already used by another program.");
    };
    tryReg(kHotkeyToggleEnabled, config_.toggleEnabledHotkey, L"toggle_enabled");
    tryReg(kHotkeyReloadConfig, config_.reloadConfigHotkey, L"reload_config");
}

void AppController::UnregisterAllHotkeys() {
    if (jumpHotkeyRegistered_) {
        UnregisterHotKey(hostHwnd_, kHotkeyJumpActive);
        jumpHotkeyRegistered_ = false;
    }
    UnregisterHotKey(hostHwnd_, kHotkeyToggleEnabled);
    UnregisterHotKey(hostHwnd_, kHotkeyReloadConfig);
}

// The jump hotkey exists only while a File Dialog is the foreground window, so it never steals keys elsewhere.
void AppController::SyncJumpHotkey(bool foregroundIsFileDialog) {
    const HotkeySpec& hk = config_.jumpActiveHotkey;
    bool want = enabled_ && foregroundIsFileDialog && hk.IsValid();
    if (want == jumpHotkeyRegistered_) return;

    if (!want) {
        UnregisterHotKey(hostHwnd_, kHotkeyJumpActive);
        jumpHotkeyRegistered_ = false;
        return;
    }
    if (RegisterHotKey(hostHwnd_, kHotkeyJumpActive, hk.modifiers, hk.vk)) {
        jumpHotkeyRegistered_ = true;
        Log(L"Hotkey %ls active", hk.raw.c_str());
        return;
    }
    Log(L"RegisterHotKey jump_active=%ls failed (%lu)", hk.raw.c_str(), GetLastError());
    if (!warnedHotkeyConflict_) {
        warnedHotkeyConflict_ = true;
        Notify(hk.raw + L" is already used by another program. Choose another jump_active hotkey in quickjump.ini.");
    }
}

void AppController::StartDialogProbe(HWND dlg) {
    probeDialog_ = dlg;
    probeDeadline_ = GetTickCount64() + kProbeWindowMs;
    SetTimer(hostHwnd_, kTimerDialogProbe, kProbeIntervalMs, nullptr);
}

void AppController::StopDialogProbe() {
    if (!probeDialog_) return;
    probeDialog_ = nullptr;
    KillTimer(hostHwnd_, kTimerDialogProbe);
}

void AppController::Disarm() {
    armedDialog_ = nullptr;
    armedExplorer_ = nullptr;
}

HWND AppController::LastExplorer() const {
    bool usable = lastExplorer_ && ExplorerTracker::IsExplorerWindow(lastExplorer_) &&
                  IsWindowVisible(lastExplorer_) && !IsIconic(lastExplorer_);
    return usable ? lastExplorer_ : nullptr; // nullptr = topmost Explorer window
}

bool AppController::IsTransientShellWindow(HWND hwnd) {
    std::wstring cls = ClassOf(hwnd);
    return cls == L"Shell_TrayWnd" ||                      // Taskbar
           cls == L"Shell_SecondaryTrayWnd" ||             // Taskbar on other monitors
           cls == L"TaskListThumbnailWnd" ||               // Taskbar thumbnails
           cls == L"XamlExplorerHostIslandWindow" ||       // Win11 Alt+Tab / Task View / Snap
           cls == L"MultitaskingViewFrame" ||              // Win10 Alt+Tab
           cls == L"TaskSwitcherWnd" ||                    // Win7 Alt+Tab
           cls == L"ForegroundStaging" ||
           cls == L"NotifyIconOverflowWindow" ||           // Win10 tray overflow
           cls == L"TopLevelWindowForOverflowXamlIsland" || // Win11 tray overflow
           cls == L"Windows.UI.Core.CoreWindow" ||         // Start, Search, Action Center
           cls == L"#32768";                               // Popup menu
}

void AppController::OnForegroundChanged(HWND hwnd) {
    if (busy_) {
        deferredForeground_ = hwnd;
        return;
    }
    hwnd = RootOf(hwnd);
    if (!hwnd || !IsWindow(hwnd)) return;

    // quickjump.ini edits apply on the next window switch: one timestamp check, no watcher thread or polling.
    if (ConfigFileChanged()) {
        Log(L"quickjump.ini changed; reloading");
        ReloadConfig();
    }

    const bool isDialogWindow = DialogSwitcher::IsDialogWindow(hwnd);
    const bool isFileDialog = isDialogWindow && DialogSwitcher::IsFileDialog(hwnd);
    if (LogEnabled()) Log(L"Foreground %p [%ls]%ls", hwnd, ClassOf(hwnd).c_str(), isFileDialog ? L" file dialog" : L"");

    if (hwnd != cycleDialog_) cycleDialog_ = nullptr;
    SyncJumpHotkey(isFileDialog);
    // A dialog that was just opened is activated before its controls exist; keep checking until they do.
    if (isDialogWindow && !isFileDialog && enabled_) {
        StartDialogProbe(hwnd);
    } else {
        StopDialogProbe();
    }

    // Taskbar, Alt+Tab, Start...: neither arm nor disarm Click-Switch.
    if (IsTransientShellWindow(hwnd)) return;

    if (ExplorerTracker::IsExplorerWindow(hwnd)) {
        lastExplorer_ = hwnd;
        if (enabled_ && config_.clickSwitch && lastDialog_ && IsWindowVisible(lastDialog_) &&
            DialogSwitcher::IsFileDialog(lastDialog_)) {
            armedDialog_ = lastDialog_;
            armedExplorer_ = hwnd;
            armedTick_ = GetTickCount64();
            Log(L"Click-Switch armed: dialog %p <- Explorer %p", armedDialog_, hwnd);
        }
        return;
    }

    if (isDialogWindow) {
        lastDialog_ = hwnd;
        HWND explorer = armedExplorer_;
        bool armedForThis = isFileDialog && armedDialog_ == hwnd && explorer && IsWindow(explorer);
        ULONGLONG now = GetTickCount64();
        bool withinTimeout = config_.clickSwitchTimeoutMs == 0 || now - armedTick_ <= config_.clickSwitchTimeoutMs;
        bool cooledDown = !(lastJumpDialog_ == hwnd && now - lastJumpTick_ < kJumpCooldownMs);
        Disarm();
        if (armedForThis && enabled_ && config_.clickSwitch && withinTimeout && cooledDown) {
            JumpFromClick(hwnd, explorer);
        }
        FlushDeferredForeground();
        return;
    }

    // Returning through the armed dialog's disabled owner (taskbar button, Alt+Tab) keeps Click-Switch armed.
    if (armedDialog_ && IsWindow(armedDialog_)) {
        if (hwnd == GetWindow(armedDialog_, GW_OWNER) || GetLastActivePopup(hwnd) == armedDialog_) return;
    }
    Disarm();
}

void AppController::OnHotkey(int hotkeyId) {
    switch (hotkeyId) {
    case kHotkeyToggleEnabled:
        SetEnabled(!enabled_);
        return;
    case kHotkeyReloadConfig:
        ReloadConfig();
        return;
    case kHotkeyJumpActive:
        break;
    default:
        return;
    }
    if (!enabled_ || busy_) return;

    HWND dialog = RootOf(GetForegroundWindow());
    if (!DialogSwitcher::IsFileDialog(dialog)) {
        // Focus moved on before our foreground event arrived; release the key for other apps.
        SyncJumpHotkey(false);
        return;
    }
    JumpFromHotkey(dialog);
    FlushDeferredForeground();
}

void AppController::JumpFromHotkey(HWND dialog) {
    Disarm();
    CancelPendingJump();

    std::wstring path;
    {
        BusyGuard busy(busy_);
        if (config_.cycleOnRepeat && cycleDialog_ == dialog && !cyclePath_.empty()) {
            path = NextFolder(explorer_.AllFolderPaths(LastExplorer()), cyclePath_);
        } else {
            path = explorer_.ActiveFolderPath(LastExplorer());
            if (path.empty()) {
                // Most recent Explorer shows a virtual location (Home, This PC...): use the next real folder.
                auto folders = explorer_.AllFolderPaths(LastExplorer());
                if (!folders.empty()) path = folders.front().path;
            }
        }
    }
    if (path.empty()) {
        Log(L"Hotkey: no open Explorer folder to jump to");
        return;
    }
    cycleDialog_ = dialog;
    cyclePath_ = path;
    QueueJump(dialog, std::move(path), false);
}

void AppController::JumpFromClick(HWND dialog, HWND explorer) {
    std::wstring path;
    {
        BusyGuard busy(busy_);
        path = explorer_.ActiveFolderPath(explorer);
    }
    if (path.empty()) {
        Log(L"Click-Switch: Explorer %p shows no filesystem folder", explorer);
        return;
    }
    // A following hotkey press continues with the next open folder.
    cycleDialog_ = dialog;
    cyclePath_ = path;
    QueueJump(dialog, std::move(path), true);
}

void AppController::QueueJump(HWND dialog, std::wstring path, bool waitForMouseRelease) {
    pendingDialog_ = dialog;
    pendingPath_ = std::move(path);
    pendingDeadline_ = GetTickCount64() + kMaxMouseWaitMs;
    if (waitForMouseRelease && MouseButtonsDown()) {
        // The click that activated the dialog is still in progress (button, title-bar drag...);
        // navigating now would race with it, so wait for the release.
        SetTimer(hostHwnd_, kTimerPendingJump, kPendingPollMs, nullptr);
        return;
    }
    ExecutePendingJump();
}

void AppController::CancelPendingJump() {
    KillTimer(hostHwnd_, kTimerPendingJump);
    pendingDialog_ = nullptr;
    pendingPath_.clear();
}

void AppController::ExecutePendingJump() {
    HWND dialog = pendingDialog_;
    std::wstring path = std::move(pendingPath_);
    CancelPendingJump();
    if (!dialog || !IsWindow(dialog) || !enabled_) return;

    ULONGLONG start = GetTickCount64();
    SwitchResult result;
    {
        BusyGuard busy(busy_);
        result = DialogSwitcher::SwitchFolder(dialog, path, config_.focusFilenameAfterJump);
    }
    lastJumpDialog_ = dialog;
    lastJumpTick_ = GetTickCount64();
    Log(L"Jump %p -> %ls: %ls (%u ms)", dialog, path.c_str(), ResultName(result),
        static_cast<unsigned>(lastJumpTick_ - start));

    if (result == SwitchResult::AccessDenied && !warnedElevated_) {
        warnedElevated_ = true;
        Notify(L"This dialog belongs to an app running as administrator. Windows does not allow QuickJump to control it.");
    }
}

void AppController::OnTimer(UINT_PTR timerId) {
    if (busy_) return; // Retried on the next tick

    if (timerId == kTimerDialogProbe) {
        HWND dlg = probeDialog_;
        if (!dlg || !IsWindow(dlg) || RootOf(GetForegroundWindow()) != dlg || GetTickCount64() > probeDeadline_) {
            StopDialogProbe();
        } else if (DialogSwitcher::IsFileDialog(dlg)) {
            StopDialogProbe();
            Log(L"File dialog %p ready", dlg);
            SyncJumpHotkey(true);
        }
    } else if (timerId == kTimerPendingJump) {
        if (!pendingDialog_) {
            CancelPendingJump();
        } else if (!MouseButtonsDown() || GetTickCount64() >= pendingDeadline_) {
            ExecutePendingJump();
        }
    }
    FlushDeferredForeground();
}

void AppController::FlushDeferredForeground() {
    if (busy_ || !deferredForeground_) return;
    HWND hwnd = deferredForeground_;
    deferredForeground_ = nullptr;
    OnForegroundChanged(hwnd);
}

void AppController::Notify(const std::wstring& message) {
    if (callbacks_.notify) callbacks_.notify(callbacks_.user, message.c_str());
}

void AppController::NotifyStateChanged() {
    if (callbacks_.stateChanged) callbacks_.stateChanged(callbacks_.user);
}
