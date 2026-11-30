#include "tray_icon.hpp"

#include <algorithm>
#include <cwchar>
#include <vector>

namespace {

// Badge + arrow in a 16-unit design space; returns the ARGB colour of a sample point (0 = transparent).
DWORD SampleIcon(float x, float y, bool enabled) {
    auto inRoundRect = [](float px, float py, float x0, float y0, float x1, float y1, float r) {
        if (px < x0 || px > x1 || py < y0 || py > y1) return false;
        float dx = std::max({x0 + r - px, 0.0f, px - (x1 - r)});
        float dy = std::max({y0 + r - py, 0.0f, py - (y1 - r)});
        return dx * dx + dy * dy <= r * r;
    };

    bool shaft = x >= 3.5f && x <= 9.0f && y >= 7.0f && y <= 9.0f;
    bool head = x >= 8.0f && x - 8.0f <= std::min(y - 3.5f, 12.5f - y);
    if (shaft || head) return 0xFFFFFFFF;
    if (inRoundRect(x, y, 2.0f, 2.0f, 14.0f, 14.0f, 2.5f)) return enabled ? 0xFF1E78D6 : 0xFF6B7280; // Blue / slate when paused
    if (inRoundRect(x, y, 1.0f, 1.0f, 15.0f, 15.0f, 3.5f)) return enabled ? 0xFF134F8C : 0xFF4B5563;
    return 0;
}

} // namespace

// Drawn at the system's small-icon size with 4x4 supersampling, so it stays crisp at any DPI
// and no .ico resource is needed.
HICON TrayIcon::CreateAppIcon(bool enabled, int size) {
    size = std::clamp(size, 16, 256);

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = size;
    bi.bV5Height = -size; // top-down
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

    constexpr int kSub = 4;
    const float scale = 16.0f / static_cast<float>(size);
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            float a = 0, r = 0, g = 0, b = 0;
            for (int sy = 0; sy < kSub; ++sy) {
                for (int sx = 0; sx < kSub; ++sx) {
                    DWORD c = SampleIcon((px + (sx + 0.5f) / kSub) * scale, (py + (sy + 0.5f) / kSub) * scale, enabled);
                    float ca = static_cast<float>(c >> 24);
                    a += ca;
                    r += ca * ((c >> 16) & 0xFF);
                    g += ca * ((c >> 8) & 0xFF);
                    b += ca * (c & 0xFF);
                }
            }
            DWORD out = 0;
            if (a > 0) {
                // Straight (non-premultiplied) alpha, as icons expect.
                out = (static_cast<DWORD>(a / (kSub * kSub) + 0.5f) << 24) |
                      (static_cast<DWORD>(r / a + 0.5f) << 16) |
                      (static_cast<DWORD>(g / a + 0.5f) << 8) |
                      static_cast<DWORD>(b / a + 0.5f);
            }
            pixels[py * size + px] = out;
        }
    }

    std::vector<BYTE> maskBits(static_cast<size_t>((size + 15) / 16) * 2 * size, 0);
    HBITMAP hMask = CreateBitmap(size, size, 1, 1, maskBits.data());
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

void TrayIcon::Create(HWND hwnd) {
    hwnd_ = hwnd;
    int size = GetSystemMetrics(SM_CXSMICON);
    activeIcon_ = CreateAppIcon(true, size);
    pausedIcon_ = CreateAppIcon(false, size);

    nid_.cbSize = sizeof(NOTIFYICONDATAW);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uCallbackMessage = kWmTrayCallback;
}

void TrayIcon::Destroy() {
    if (added_) {
        nid_.uFlags = 0;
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

void TrayIcon::UpdateState(bool visible, bool enabled, const std::wstring& hotkey) {
    visible_ = visible;
    enabled_ = enabled;
    hotkey_ = hotkey;

    if (!visible) {
        if (added_) {
            nid_.uFlags = 0;
            Shell_NotifyIconW(NIM_DELETE, &nid_);
            added_ = false;
        }
        return;
    }

    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.hIcon = enabled ? activeIcon_ : pausedIcon_;
    std::wstring tip = enabled ? L"QuickJump - Active" : L"QuickJump - Paused";
    if (enabled && !hotkey.empty()) tip += L" (" + hotkey + L")";
    wcsncpy_s(nid_.szTip, tip.c_str(), _TRUNCATE);

    if (!added_) {
        added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    } else if (!Shell_NotifyIconW(NIM_MODIFY, &nid_)) {
        added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    }
}

void TrayIcon::OnTaskbarCreated() {
    added_ = false;
    UpdateState(visible_, enabled_, hotkey_);
}

void TrayIcon::Notify(const wchar_t* message, bool warning) {
    if (!added_) return;
    nid_.uFlags = NIF_INFO;
    nid_.dwInfoFlags = warning ? NIIF_WARNING : NIIF_INFO;
    wcsncpy_s(nid_.szInfoTitle, L"QuickJump", _TRUNCATE);
    wcsncpy_s(nid_.szInfo, message, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::ShowContextMenu(const MenuState& state) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    std::wstring status = state.enabled ? L"QuickJump - Active" : L"QuickJump - Paused";
    if (!state.hotkey.empty()) status += L" (" + state.hotkey + L")";
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, status.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdToggle, state.enabled ? L"Pause" : L"Resume");
    AppendMenuW(menu, MF_STRING | (state.autostart ? MF_CHECKED : MF_UNCHECKED), kCmdAutostart, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdOpenConfig, L"Open quickjump.ini");
    AppendMenuW(menu, MF_STRING, kCmdReload, L"Reload quickjump.ini");
    if (state.hasLog) AppendMenuW(menu, MF_STRING, kCmdOpenLog, L"Open quickjump.log");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}
