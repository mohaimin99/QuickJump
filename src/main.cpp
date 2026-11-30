#include "app_controller.hpp"
#include "config.hpp"
#include "tray_icon.hpp"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

namespace {

struct AppContext {
    AppController controller;
    TrayIcon tray;
    std::wstring configPath;
    UINT taskbarCreatedMsg = 0;
};

void OnStateChanged(void* userData) {
    auto* ctx = reinterpret_cast<AppContext*>(userData);
    ctx->tray.UpdateState(ctx->controller.Config().showTrayIcon, ctx->controller.IsEnabled());
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<AppContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (ctx && ctx->taskbarCreatedMsg != 0 && msg == ctx->taskbarCreatedMsg) {
        ctx->tray.UpdateState(ctx->controller.Config().showTrayIcon, ctx->controller.IsEnabled());
        return 0;
    }

    switch (msg) {
    case WM_HOTKEY:
        if (ctx) ctx->controller.OnHotkey(static_cast<int>(wParam));
        return 0;

    case TrayIcon::kWmTrayCallback:
        if (!ctx) return 0;
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            ctx->tray.ShowContextMenu();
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
        case TrayIcon::kCmdReload:
            ctx->controller.ReloadConfig();
            break;
        case TrayIcon::kCmdOpenConfig:
            ShellExecuteW(nullptr, L"open", ctx->configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
            ctx->tray.Destroy();
            ctx->controller.Shutdown();
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    // PerMonitorV2 (-4) on Win10 1703+, fallback to Vista/Win7/Win8 SetProcessDPIAware.
    using SetCtxFn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<SetCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (fn) {
        if (fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) return;
    }
    using SetLegacyDpiFn = BOOL(WINAPI*)();
    auto fnLegacy = reinterpret_cast<SetLegacyDpiFn>(GetProcAddress(user32, "SetProcessDPIAware"));
    if (fnLegacy) {
        fnLegacy();
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\QuickJump_SingleInstance_Mutex");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    EnableDpiAwareness();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"QuickJumpHiddenHostWnd";
    RegisterClassExW(&wc);

    // Real top-level hidden window (not HWND_MESSAGE) so it receives TaskbarCreated & WM_HOTKEY reliably.
    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"QuickJump", 0,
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

    ctx.controller.SetOnStateChangedCallback(OnStateChanged, &ctx);
    ctx.controller.Initialize(hwnd, ctx.configPath);
    ctx.tray.Create(hwnd, hInst, &ctx.controller);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return static_cast<int>(msg.wParam);
}
