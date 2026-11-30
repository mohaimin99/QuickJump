#include "app_controller.hpp"
#include "autostart.hpp"
#include "config.hpp"
#include "log.hpp"
#include "tray_icon.hpp"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cwchar>

namespace {

constexpr wchar_t kHostWindowClass[] = L"QuickJumpHiddenHostWnd";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\QuickJump_SingleInstance_Mutex";
constexpr UINT kWmSecondInstance = WM_APP + 1;

struct AppContext {
    AppController controller;
    TrayIcon tray;
    std::wstring configPath;
    UINT taskbarCreatedMsg = 0;
};

void OnStateChanged(void* userData) {
    auto* ctx = reinterpret_cast<AppContext*>(userData);
    const AppConfig& cfg = ctx->controller.Config();
    ctx->tray.UpdateState(cfg.showTrayIcon, ctx->controller.IsEnabled(), cfg.jumpActiveHotkey.raw);
}

void OnNotify(void* userData, const wchar_t* message) {
    reinterpret_cast<AppContext*>(userData)->tray.Notify(message);
}

void ShowTrayMenu(AppContext& ctx) {
    TrayIcon::MenuState state;
    state.enabled = ctx.controller.IsEnabled();
    state.autostart = IsAutostartEnabled();
    state.hasLog = LogEnabled();
    state.hotkey = ctx.controller.Config().jumpActiveHotkey.raw;
    ctx.tray.ShowContextMenu(state);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<AppContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (ctx && ctx->taskbarCreatedMsg != 0 && msg == ctx->taskbarCreatedMsg) {
        ctx->tray.OnTaskbarCreated();
        return 0;
    }

    switch (msg) {
    case WM_HOTKEY:
        if (ctx) ctx->controller.OnHotkey(static_cast<int>(wParam));
        return 0;

    case WM_TIMER:
        if (ctx) ctx->controller.OnTimer(wParam);
        return 0;

    case kWmSecondInstance:
        // Launching QuickJump again re-reads the config and confirms it is running.
        if (ctx) {
            ctx->controller.ReloadConfig();
            ctx->tray.Notify(L"QuickJump is already running. Settings reloaded.", false);
        }
        return 0;

    case TrayIcon::kWmTrayCallback:
        if (!ctx) return 0;
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            ShowTrayMenu(*ctx);
        } else if (LOWORD(lParam) == WM_LBUTTONDBLCLK) {
            ctx->controller.SetEnabled(!ctx->controller.IsEnabled());
        }
        return 0;

    case WM_COMMAND:
        if (!ctx) return 0;
        switch (LOWORD(wParam)) {
        case TrayIcon::kCmdToggle:
            ctx->controller.SetEnabled(!ctx->controller.IsEnabled());
            break;
        case TrayIcon::kCmdAutostart:
            if (!SetAutostartEnabled(!IsAutostartEnabled())) {
                ctx->tray.Notify(L"Could not change the Start with Windows setting.");
            }
            break;
        case TrayIcon::kCmdReload:
            ctx->controller.ReloadConfig();
            break;
        case TrayIcon::kCmdOpenConfig:
            ShellExecuteW(nullptr, L"open", ctx->configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case TrayIcon::kCmdOpenLog:
            ShellExecuteW(nullptr, L"open", LogPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case TrayIcon::kCmdExit:
            DestroyWindow(hwnd);
            break;
        default:
            break;
        }
        return 0;

    case WM_DESTROY:
        if (ctx) {
            ctx->controller.Shutdown();
            ctx->tray.Destroy();
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool HasArgument(const wchar_t* name) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc && !found; ++i) {
        const wchar_t* arg = argv[i];
        while (*arg == L'-' || *arg == L'/') ++arg;
        found = _wcsicmp(arg, name) == 0;
    }
    LocalFree(argv);
    return found;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    // "QuickJump.exe --exit" stops a running instance (handy for updates and scripts).
    if (HasArgument(L"exit")) {
        if (HWND running = FindWindowW(kHostWindowClass, nullptr)) PostMessageW(running, WM_CLOSE, 0, 0);
        return 0;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND running = FindWindowW(kHostWindowClass, nullptr)) PostMessageW(running, kWmSecondInstance, 0, 0);
        CloseHandle(mutex);
        return 0;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kHostWindowClass;
    RegisterClassExW(&wc);

    // Real top-level hidden window (not HWND_MESSAGE) so it receives TaskbarCreated & WM_HOTKEY reliably.
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW, wc.lpszClassName, L"QuickJump", 0,
        0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);

    if (!hwnd) {
        CoUninitialize();
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    AppContext ctx;
    ctx.configPath = GetConfigFilePath();
    ctx.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ctx));

    ctx.tray.Create(hwnd);
    AppController::Callbacks callbacks;
    callbacks.stateChanged = OnStateChanged;
    callbacks.notify = OnNotify;
    callbacks.user = &ctx;
    ctx.controller.Initialize(hwnd, ctx.configPath, callbacks);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return static_cast<int>(msg.wParam);
}
