#include "dialog_switcher.hpp"

#include <shlobj.h>
#include <cwchar>

namespace {

std::wstring GetClass(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t cls[128] = {};
    int len = GetClassNameW(hwnd, cls, 127);
    return len > 0 ? std::wstring(cls, len) : std::wstring{};
}

std::wstring NormalizeFolderPath(std::wstring path) {
    while (!path.empty() && (path.back() == L' ' || path.back() == L'\t' || path.back() == L'"')) {
        path.pop_back();
    }
    while (!path.empty() && (path.front() == L' ' || path.front() == L'\t' || path.front() == L'"')) {
        path.erase(path.begin());
    }
    if (path.size() == 2 && path[1] == L':') {
        path.push_back(L'\\');
    } else if (path.size() > 3 && path.back() == L'\\') {
        path.pop_back();
    }
    return path;
}

bool ActivateAddressBar(HWND dlg, HWND addrEdit, HWND breadcrumbTb) {
    if (!addrEdit) return false;
    if (IsWindowVisible(addrEdit)) return true;

    if (breadcrumbTb && IsWindow(breadcrumbTb)) {
        RECT rc{};
        if (GetClientRect(breadcrumbTb, &rc) && rc.right > rc.left + 8) {
            LPARAM clickPt = MAKELPARAM(rc.right - 6, (rc.top + rc.bottom) / 2);
            SendMessageW(breadcrumbTb, WM_LBUTTONDOWN, MK_LBUTTON, clickPt);
            SendMessageW(breadcrumbTb, WM_LBUTTONUP, 0, clickPt);

            for (int i = 0; i < 12; ++i) {
                if (IsWindowVisible(addrEdit)) return true;
                Sleep(5);
            }
        }
    }

    // Fallback: if breadcrumb spans the whole toolbar width, press F4 while dialog is foreground.
    if (GetForegroundWindow() == dlg) {
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_F4;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_F4;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));

        for (int i = 0; i < 12; ++i) {
            if (IsWindowVisible(addrEdit)) return true;
            Sleep(5);
        }
    }

    return IsWindowVisible(addrEdit) != FALSE;
}

bool SwitchViaFilenameEdit(HWND dlg, HWND fnEdit, const std::wstring& folderPath) {
    if (!fnEdit || !IsWindow(fnEdit)) return false;

    int len = GetWindowTextLengthW(fnEdit);
    std::wstring savedName;
    if (len > 0 && len < 4096) {
        savedName.resize(static_cast<size_t>(len) + 1);
        int copied = GetWindowTextW(fnEdit, savedName.data(), len + 1);
        savedName.resize(static_cast<size_t>(copied));
    }

    std::wstring navPath = folderPath;
    if (!navPath.empty() && navPath.back() != L'\\') {
        navPath.push_back(L'\\');
    }

    SendMessageW(fnEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(navPath.c_str()));

    HWND okBtn = GetDlgItem(dlg, IDOK);
    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(okBtn));

    // Wait briefly for navigation so restoring savedName doesn't race with IDOK handling.
    for (int i = 0; i < 12; ++i) {
        Sleep(8);
        wchar_t cur[64] = {};
        GetWindowTextW(fnEdit, cur, 63);
        if (wcscmp(cur, navPath.c_str()) != 0) break;
    }

    if (!savedName.empty()) {
        SendMessageW(fnEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(savedName.c_str()));
    } else {
        SendMessageW(fnEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
    }

    return true;
}

struct DialogScanCtx {
    bool hasDuiView = false;
    bool hasBreadcrumb = false;
    bool hasShellDefView = false;
    bool hasBrowseForFolder = false;
    HWND addrEdit = nullptr;
    HWND breadcrumbTb = nullptr;
    HWND modernFnEdit = nullptr;
    HWND legacyFnEdit = nullptr;
};

BOOL CALLBACK EnumDialogChildProc(HWND c, LPARAM lp) {
    auto* s = reinterpret_cast<DialogScanCtx*>(lp);
    wchar_t cls[128] = {};
    if (GetClassNameW(c, cls, 127) <= 0) return TRUE;
    int id = GetDlgCtrlID(c);

    if (wcscmp(cls, L"DUIViewWndClassName") == 0) {
        s->hasDuiView = true;
    } else if (wcscmp(cls, L"Breadcrumb Parent") == 0) {
        s->hasBreadcrumb = true;
        HWND tb = GetWindow(c, GW_CHILD);
        if (tb && GetClass(tb) == L"ToolbarWindow32") {
            s->breadcrumbTb = tb;
        }
    } else if (wcscmp(cls, L"SHELLDLL_DefView") == 0) {
        s->hasShellDefView = true;
    } else if (wcscmp(cls, L"SHBrowseForFolder ShellNameSpace Control") == 0) {
        s->hasBrowseForFolder = true;
    } else if (wcscmp(cls, L"Edit") == 0) {
        if (id == 41477) {
            s->addrEdit = c;
        } else {
            HWND p1 = GetParent(c);
            std::wstring p1cls = GetClass(p1);
            if (p1cls == L"ComboBox") {
                HWND p2 = GetParent(p1);
                std::wstring p2cls = GetClass(p2);
                if (p2cls == L"FloatNotifySink" && !s->modernFnEdit) {
                    s->modernFnEdit = c;
                } else if (p2cls == L"ComboBoxEx32" && !s->legacyFnEdit) {
                    s->legacyFnEdit = c;
                }
            } else if (id == 0x047C && !s->legacyFnEdit) {
                s->legacyFnEdit = c;
            }
        }
    }
    return TRUE;
}

} // namespace

DialogControls DialogSwitcher::InspectDialog(HWND hwnd) {
    DialogControls info;
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return info;
    if (GetClass(hwnd) != L"#32770") return info;

    DialogScanCtx ctx;
    EnumChildWindows(hwnd, EnumDialogChildProc, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.hasBrowseForFolder) {
        info.kind = DialogKind::BrowseForFolder;
    } else if (ctx.hasDuiView && (ctx.hasBreadcrumb || ctx.hasShellDefView)) {
        info.kind = DialogKind::ModernFileDialog;
        info.addrEdit = ctx.addrEdit;
        info.breadcrumbToolbar = ctx.breadcrumbTb;
        info.filenameEdit = ctx.modernFnEdit ? ctx.modernFnEdit : ctx.legacyFnEdit;
    } else if (!ctx.hasDuiView && ctx.hasShellDefView && ctx.legacyFnEdit) {
        info.kind = DialogKind::LegacyFileDialog;
        info.filenameEdit = ctx.legacyFnEdit;
    }

    return info;
}

bool DialogSwitcher::IsFileDialog(HWND hwnd) {
    return InspectDialog(hwnd).kind != DialogKind::None;
}

bool DialogSwitcher::SwitchFolder(HWND dlg, const std::wstring& folderPath, bool focusFilenameAfterJump) {
    if (folderPath.empty()) return false;
    std::wstring normalized = NormalizeFolderPath(folderPath);
    if (normalized.empty()) return false;

    DialogControls ctrl = InspectDialog(dlg);
    if (ctrl.kind == DialogKind::None) return false;

    if (ctrl.kind == DialogKind::BrowseForFolder) {
        SendMessageW(dlg, BFFM_SETSELECTIONW, TRUE, reinterpret_cast<LPARAM>(normalized.c_str()));
        return true;
    }

    if (ctrl.kind == DialogKind::ModernFileDialog && ctrl.addrEdit) {
        if (ActivateAddressBar(dlg, ctrl.addrEdit, ctrl.breadcrumbToolbar)) {
            SendMessageW(ctrl.addrEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(normalized.c_str()));
            PostMessageW(ctrl.addrEdit, WM_KEYDOWN, VK_RETURN, 0);
            PostMessageW(ctrl.addrEdit, WM_KEYUP, VK_RETURN, 0);

            // Wait briefly for address edit to commit and hide.
            for (int i = 0; i < 16; ++i) {
                Sleep(5);
                if (!IsWindowVisible(ctrl.addrEdit)) break;
            }

            if (focusFilenameAfterJump && ctrl.filenameEdit && IsWindow(ctrl.filenameEdit)) {
                PostMessageW(dlg, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(ctrl.filenameEdit), TRUE);
            }
            return true;
        }
    }

    // Legacy dialog or modern dialog fallback without reachable address bar.
    bool ok = SwitchViaFilenameEdit(dlg, ctrl.filenameEdit, normalized);
    if (ok && focusFilenameAfterJump && ctrl.filenameEdit && IsWindow(ctrl.filenameEdit)) {
        PostMessageW(dlg, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(ctrl.filenameEdit), TRUE);
    }
    return ok;
}
