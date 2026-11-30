#include "tray_icon.hpp"
#include "app_controller.hpp"

#include <cwchar>
#include <string>

HICON TrayIcon::CreateAppIcon(bool enabled) {
    // Programmatic 16x16 crisp folder+arrow icon so no external .ico file is required.
    constexpr int W = 16;
    constexpr int H = 16;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = W;
    bi.bV5Height = -H; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    DWORD* pixels = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS,
                                      reinterpret_cast<void**>(&pixels), nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !pixels) return LoadIconW(nullptr, IDI_APPLICATION);

    auto px = [&](int x, int y, DWORD argb) {
        if (x >= 0 && x < W && y >= 0 && y < H) pixels[y * W + x] = argb;
    };

    const DWORD bg = enabled ? 0xFF1E78D6 : 0xFF6B7280;     // Blue when active, Slate gray when paused
    const DWORD border = enabled ? 0xFF134F8C : 0xFF4B5563;
    const DWORD arrow = 0xFFFFFFFF;

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            px(x, y, 0x00000000);
        }
    }

    // Rounded square badge
    for (int y = 1; y < H - 1; ++y) {
        for (int x = 1; x < W - 1; ++x) {
            bool corner = (x == 1 || x == W - 2) && (y == 1 || y == H - 2);
            if (corner) continue;
            bool isEdge = (x == 1 || x == W - 2 || y == 1 || y == H - 2);
            px(x, y, isEdge ? border : bg);
        }
    }

    // Quick-jump right arrow / chevron inside badge
    for (int x = 4; x <= 11; ++x) {
        px(x, 7, arrow);
        px(x, 8, arrow);
    }
    px(9, 5, arrow); px(9, 6, arrow); px(10, 6, arrow);
    px(9, 9, arrow); px(10, 9, arrow); px(9, 10, arrow);

    HBITMAP hMask = CreateBitmap(W, H, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

bool TrayIcon::Create(HWND hwnd, HINSTANCE /*hInst*/, AppController* controller) {
    hwnd_ = hwnd;
    controller_ = controller;
    activeIcon_ = CreateAppIcon(true);
    pausedIcon_ = CreateAppIcon(false);

    nid_.cbSize = sizeof(NOTIFYICONDATAW);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = kWmTrayCallback;
    nid_.hIcon = activeIcon_;
    wcscpy_s(nid_.szTip, L"QuickJump - Active");

    UpdateState(controller_->Config().showTrayIcon, controller_->IsEnabled());
    return true;
}

void TrayIcon::Destroy() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
    if (activeIcon_) {
        DestroyIcon(activeIcon_);
        activeIcon_ = nullptr;
    }
    if (pausedIcon_) {
        DestroyIcon(pausedIcon_);
        pausedIcon_ = nullptr;
    }
}

void TrayIcon::UpdateState(bool visible, bool enabled) {
    lastEnabled_ = enabled;

    if (!visible) {
        if (added_) {
            Shell_NotifyIconW(NIM_DELETE, &nid_);
            added_ = false;
        }
        return;
    }

    nid_.hIcon = enabled ? activeIcon_ : pausedIcon_;
    if (enabled) {
        const auto& hk = controller_->Config().jumpActiveHotkey;
        if (hk.IsValid()) {
            std::wstring tip = L"QuickJump - Active (" + hk.raw + L")";
            wcsncpy_s(nid_.szTip, tip.c_str(), _TRUNCATE);
        } else {
            wcscpy_s(nid_.szTip, L"QuickJump - Active");
        }
    } else {
        wcscpy_s(nid_.szTip, L"QuickJump - Paused");
    }

    if (!added_) {
        added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid_);
    }
}

void TrayIcon::ShowContextMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0,
                lastEnabled_ ? L"QuickJump (Active)" : L"QuickJump (Paused)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdToggle, lastEnabled_ ? L"Pause QuickJump" : L"Resume QuickJump");
    AppendMenuW(menu, MF_STRING, kCmdReload, L"Reload quickjump.ini");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfig, L"Open quickjump.ini");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}
